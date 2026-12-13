#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <furi.h>
#include <storage/storage.h>
#include <flipper_application/flipper_application.h>
#include <applications/main/nfc/helpers/nfc_supported_cards.h>
#include <applications/main/nfc/plugins/supported_cards/nfc_supported_card_plugin.h>

/* ---------- Fake environment & instrumentation ---------- */

#define MAX_FS_FILES   32
#define MAX_FILE_BYTES 16384
#define MAX_TRACE      64
#define ELF_HEAP_COST  (8 * 1024U)

typedef struct {
    bool used;
    bool is_dir;
    char name[128]; // basename under /data/plugins
    uint64_t size;
    uint32_t timestamp;
    uint8_t data[MAX_FILE_BYTES];
    size_t data_len;
    bool has_plugin;
    bool is_plugin_flag;
    FlipperAppPluginDescriptor descriptor;
} FakeFile;

struct Storage {
    int dummy;
};

struct File {
    bool is_open;
    bool is_dir;
    bool write_mode;
    size_t dir_cursor;
    int file_idx;
    size_t offset;
};

struct FlipperApplication {
    int file_idx;
    bool mapped;
};

static struct Storage g_storage;
static FakeFile g_files[MAX_FS_FILES];
static size_t g_free_heap = 128 * 1024U;
static bool g_readonly_fs = false;
static bool g_dir_missing = false;

static int g_storage_open_refs = 0;
static int g_dir_open_calls = 0;
static int g_stat_calls = 0;
static int g_timestamp_calls = 0;
static int g_index_write_opens = 0;
static int g_elf_preload_calls = 0;
static int g_elf_map_calls = 0;
static int g_elf_free_calls = 0;
static int g_live_elfs = 0;
static int g_max_live_elfs = 0;
static char g_last_loaded_plugin[128];

static char g_eval_trace[MAX_TRACE][64];
static size_t g_eval_trace_len = 0;

static void reset_counters(void) {
    g_dir_open_calls = 0;
    g_stat_calls = 0;
    g_timestamp_calls = 0;
    g_index_write_opens = 0;
    g_elf_preload_calls = 0;
    g_elf_map_calls = 0;
    g_elf_free_calls = 0;
    g_max_live_elfs = g_live_elfs;
    g_last_loaded_plugin[0] = '\0';
    g_eval_trace_len = 0;
}

static void reset_fs(void) {
    memset(g_files, 0, sizeof(g_files));
    g_free_heap = 128 * 1024U;
    g_readonly_fs = false;
    g_dir_missing = false;
    g_live_elfs = 0;
    reset_counters();
}

static const char* strip_plugins_prefix(const char* path) {
    const char* prefix = "/data/plugins/";
    size_t plen = strlen(prefix);
    if(strncmp(path, prefix, plen) == 0) {
        return path + plen;
    }
    return NULL;
}

static int find_file_by_name(const char* name) {
    for(int i = 0; i < MAX_FS_FILES; i++) {
        if(g_files[i].used && strcmp(g_files[i].name, name) == 0) {
            return i;
        }
    }
    return -1;
}

static int alloc_file_slot(const char* name) {
    int idx = find_file_by_name(name);
    if(idx >= 0) return idx;
    for(int i = 0; i < MAX_FS_FILES; i++) {
        if(!g_files[i].used) {
            memset(&g_files[i], 0, sizeof(g_files[i]));
            g_files[i].used = true;
            strncpy(g_files[i].name, name, sizeof(g_files[i].name) - 1);
            return i;
        }
    }
    assert(false && "Out of fake FS slots");
    return -1;
}

static void add_fake_plugin(
    const char* base_name,
    uint64_t size,
    uint32_t timestamp,
    const NfcSupportedCardsPlugin* plugin) {
    char filename[128];
    snprintf(filename, sizeof(filename), "%s_parser.fal", base_name);
    int idx = alloc_file_slot(filename);
    g_files[idx].is_dir = false;
    g_files[idx].size = size;
    g_files[idx].timestamp = timestamp;
    g_files[idx].has_plugin = true;
    g_files[idx].is_plugin_flag = true;
    g_files[idx].descriptor.appid = NFC_SUPPORTED_CARD_PLUGIN_APP_ID;
    g_files[idx].descriptor.ep_api_version = NFC_SUPPORTED_CARD_PLUGIN_API_VERSION;
    g_files[idx].descriptor.entry_point = plugin;
}

static void add_fake_misc_file(const char* name, bool is_dir, uint64_t size, uint32_t timestamp) {
    int idx = alloc_file_slot(name);
    g_files[idx].is_dir = is_dir;
    g_files[idx].size = size;
    g_files[idx].timestamp = timestamp;
    g_files[idx].has_plugin = false;
}

static void remove_fake_file(const char* name) {
    int idx = find_file_by_name(name);
    assert(idx >= 0);
    g_files[idx].used = false;
}

/* ---------- Stub implementations ---------- */

size_t memmgr_get_free_heap(void) {
    return g_free_heap;
}

void* furi_record_open(const char* name) {
    assert(strcmp(name, RECORD_STORAGE) == 0);
    g_storage_open_refs++;
    return &g_storage;
}

void furi_record_close(const char* name) {
    assert(strcmp(name, RECORD_STORAGE) == 0);
    assert(g_storage_open_refs > 0);
    g_storage_open_refs--;
}

const ElfApiInterface* composite_api_resolver_get(CompositeApiResolver* resolver) {
    (void)resolver;
    return (const ElfApiInterface*)0x1234;
}

File* storage_file_alloc(Storage* storage) {
    assert(storage == &g_storage);
    return (File*)calloc(1, sizeof(File));
}

void storage_file_free(File* file) {
    free(file);
}

bool storage_file_open(
    File* file,
    const char* path,
    FS_AccessMode access_mode,
    FS_OpenMode open_mode) {
    assert(file);
    file->is_open = false;
    file->is_dir = false;
    file->offset = 0;

    const char* name = strip_plugins_prefix(path);
    if(!name) return false;

    if((access_mode & FSAM_WRITE) != 0) {
        g_index_write_opens++;
        if(g_readonly_fs) return false;
        int idx = alloc_file_slot(name);
        if(open_mode == FSOM_CREATE_ALWAYS) {
            g_files[idx].data_len = 0;
            g_files[idx].size = 0;
        }
        g_files[idx].is_dir = false;
        file->file_idx = idx;
        file->write_mode = true;
        file->is_open = true;
        return true;
    }

    int idx = find_file_by_name(name);
    if(idx < 0 || g_files[idx].is_dir) return false;
    file->file_idx = idx;
    file->write_mode = false;
    file->is_open = true;
    return true;
}

bool storage_file_close(File* file) {
    assert(file);
    file->is_open = false;
    return true;
}

size_t storage_file_read(File* file, void* buff, size_t bytes_to_read) {
    assert(file && file->is_open && !file->write_mode);
    FakeFile* f = &g_files[file->file_idx];
    if(file->offset >= f->data_len) return 0;
    size_t avail = f->data_len - file->offset;
    size_t n = bytes_to_read < avail ? bytes_to_read : avail;
    memcpy(buff, f->data + file->offset, n);
    file->offset += n;
    return n;
}

size_t storage_file_write(File* file, const void* buff, size_t bytes_to_write) {
    assert(file && file->is_open && file->write_mode);
    if(g_readonly_fs) return 0;
    FakeFile* f = &g_files[file->file_idx];
    if(file->offset + bytes_to_write > MAX_FILE_BYTES) return 0;
    memcpy(f->data + file->offset, buff, bytes_to_write);
    file->offset += bytes_to_write;
    if(file->offset > f->data_len) {
        f->data_len = file->offset;
        f->size = f->data_len;
    }
    return bytes_to_write;
}

bool storage_file_eof(File* file) {
    assert(file && file->is_open);
    FakeFile* f = &g_files[file->file_idx];
    return file->offset >= f->data_len;
}

bool storage_dir_open(File* file, const char* path) {
    assert(file);
    g_dir_open_calls++;
    file->is_open = false;
    file->is_dir = true;
    file->dir_cursor = 0;
    if(g_dir_missing || strcmp(path, "/data/plugins") != 0) {
        return false;
    }
    file->is_open = true;
    return true;
}

bool storage_dir_close(File* file) {
    assert(file);
    file->is_open = false;
    return true;
}

bool storage_dir_read(File* file, FileInfo* fileinfo, char* name, uint16_t name_length) {
    assert(file);
    if(!file->is_open || !file->is_dir) return false;
    while(file->dir_cursor < MAX_FS_FILES) {
        size_t i = file->dir_cursor++;
        if(!g_files[i].used) continue;
        if(fileinfo) {
            fileinfo->flags = g_files[i].is_dir ? FSF_DIRECTORY : 0;
            fileinfo->size = g_files[i].size;
        }
        if(name && name_length > 0) {
            strncpy(name, g_files[i].name, name_length - 1);
            name[name_length - 1] = '\0';
        }
        return true;
    }
    return false;
}

FS_Error storage_common_timestamp(Storage* storage, const char* path, uint32_t* timestamp) {
    assert(storage == &g_storage);
    g_timestamp_calls++;
    const char* name = strip_plugins_prefix(path);
    if(!name) return FSE_NOT_EXIST;
    int idx = find_file_by_name(name);
    if(idx < 0) return FSE_NOT_EXIST;
    if(timestamp) *timestamp = g_files[idx].timestamp;
    return FSE_OK;
}

FS_Error storage_common_stat(Storage* storage, const char* path, FileInfo* fileinfo) {
    assert(storage == &g_storage);
    g_stat_calls++;
    const char* name = strip_plugins_prefix(path);
    if(!name) return FSE_NOT_EXIST;
    int idx = find_file_by_name(name);
    if(idx < 0) return FSE_NOT_EXIST;
    if(fileinfo) {
        fileinfo->flags = g_files[idx].is_dir ? FSF_DIRECTORY : 0;
        fileinfo->size = g_files[idx].size;
    }
    return FSE_OK;
}

FS_Error storage_common_remove(Storage* storage, const char* path) {
    assert(storage == &g_storage);
    const char* name = strip_plugins_prefix(path);
    if(!name) return FSE_NOT_EXIST;
    int idx = find_file_by_name(name);
    if(idx < 0) return FSE_NOT_EXIST;
    g_files[idx].used = false;
    return FSE_OK;
}

FS_Error storage_common_rename(Storage* storage, const char* old_path, const char* new_path) {
    assert(storage == &g_storage);
    if(g_readonly_fs) return FSE_DENIED;
    const char* old_name = strip_plugins_prefix(old_path);
    const char* new_name = strip_plugins_prefix(new_path);
    if(!old_name || !new_name) return FSE_NOT_EXIST;
    int old_idx = find_file_by_name(old_name);
    if(old_idx < 0) return FSE_NOT_EXIST;
    int new_idx = find_file_by_name(new_name);
    if(new_idx >= 0 && new_idx != old_idx) {
        g_files[new_idx].used = false;
    }
    strncpy(g_files[old_idx].name, new_name, sizeof(g_files[old_idx].name) - 1);
    g_files[old_idx].name[sizeof(g_files[old_idx].name) - 1] = '\0';
    return FSE_OK;
}

FlipperApplication*
    flipper_application_alloc(Storage* storage, const ElfApiInterface* api_interface) {
    assert(storage == &g_storage);
    assert(api_interface != NULL);
    FlipperApplication* app = (FlipperApplication*)calloc(1, sizeof(FlipperApplication));
    app->file_idx = -1;
    return app;
}

void flipper_application_free(FlipperApplication* app) {
    assert(app);
    g_elf_free_calls++;
    if(app->mapped) {
        g_live_elfs--;
        g_free_heap += ELF_HEAP_COST;
        app->mapped = false;
    }
    free(app);
}

FlipperApplicationPreloadStatus
    flipper_application_preload(FlipperApplication* app, const char* path) {
    assert(app);
    g_elf_preload_calls++;
    const char* name = strip_plugins_prefix(path);
    if(!name) return FlipperApplicationPreloadStatusInvalidFile;
    int idx = find_file_by_name(name);
    if(idx < 0 || !g_files[idx].has_plugin) {
        return FlipperApplicationPreloadStatusInvalidFile;
    }
    app->file_idx = idx;
    strncpy(g_last_loaded_plugin, name, sizeof(g_last_loaded_plugin) - 1);
    return FlipperApplicationPreloadStatusSuccess;
}

bool flipper_application_is_plugin(FlipperApplication* app) {
    assert(app && app->file_idx >= 0);
    return g_files[app->file_idx].is_plugin_flag;
}

FlipperApplicationLoadStatus flipper_application_map_to_memory(FlipperApplication* app) {
    assert(app && app->file_idx >= 0);
    g_elf_map_calls++;
    app->mapped = true;
    g_live_elfs++;
    if(g_live_elfs > g_max_live_elfs) g_max_live_elfs = g_live_elfs;
    if(g_free_heap >= ELF_HEAP_COST) {
        g_free_heap -= ELF_HEAP_COST;
    } else {
        g_free_heap = 0;
    }
    return FlipperApplicationLoadStatusSuccess;
}

const FlipperAppPluginDescriptor*
    flipper_application_plugin_get_descriptor(FlipperApplication* app) {
    assert(app && app->file_idx >= 0);
    return &g_files[app->file_idx].descriptor;
}

/* ---------- Mock NFC parser plugins ---------- */

static void record_trace(const char* label) {
    assert(g_eval_trace_len < MAX_TRACE);
    strncpy(g_eval_trace[g_eval_trace_len], label, sizeof(g_eval_trace[0]) - 1);
    g_eval_trace[g_eval_trace_len][sizeof(g_eval_trace[0]) - 1] = '\0';
    g_eval_trace_len++;
}

#define DEFINE_MOCK_PLUGIN(IDENT, CARD_ID, PROTO)                            \
    static bool IDENT##_verify(Nfc* nfc) {                                   \
        record_trace(#IDENT ":verify");                                      \
        return nfc->card_id == (CARD_ID);                                    \
    }                                                                        \
    static bool IDENT##_read(Nfc* nfc, NfcDevice* device) {                  \
        record_trace(#IDENT ":read");                                        \
        if(nfc->card_id != (CARD_ID)) return false;                          \
        device->card_id = (CARD_ID);                                         \
        return true;                                                         \
    }                                                                        \
    static bool IDENT##_parse(const NfcDevice* device, FuriString* parsed) { \
        record_trace(#IDENT ":parse");                                       \
        if(device->card_id != (CARD_ID)) return false;                       \
        furi_string_set(parsed, #IDENT);                                     \
        return true;                                                         \
    }                                                                        \
    static const NfcSupportedCardsPlugin IDENT##_plugin = {                  \
        .protocol = (PROTO),                                                 \
        .verify = IDENT##_verify,                                            \
        .read = IDENT##_read,                                                \
        .parse = IDENT##_parse,                                              \
    }

DEFINE_MOCK_PLUGIN(card1, 1, NfcProtocolMfClassic);
DEFINE_MOCK_PLUGIN(card2, 2, NfcProtocolMfClassic);
DEFINE_MOCK_PLUGIN(card3, 3, NfcProtocolMfClassic);
DEFINE_MOCK_PLUGIN(card4, 4, NfcProtocolMfClassic);
DEFINE_MOCK_PLUGIN(card5, 5, NfcProtocolMfClassic);
DEFINE_MOCK_PLUGIN(card6, 6, NfcProtocolMfUltralight);

/* ---------- Tests ---------- */

static void test_cold_and_warm_index(void) {
    reset_fs();
    add_fake_misc_file("subdir", true, 0, 100);
    add_fake_misc_file("README.txt", false, 42, 100);
    add_fake_plugin("card1", 4000, 1001, &card1_plugin);
    add_fake_plugin("card2", 4100, 1002, &card2_plugin);
    add_fake_plugin("card3", 4200, 1003, &card3_plugin);
    add_fake_plugin("card6", 3500, 1006, &card6_plugin);

    // Cold load: loads all 4 plugins once, persists index, leaves 0 ELFs mapped.
    NfcSupportedCards* sc = nfc_supported_cards_alloc(NULL);
    nfc_supported_cards_load_cache(sc);
    assert(g_elf_preload_calls == 4);
    assert(g_elf_map_calls == 4);
    assert(g_live_elfs == 0);
    assert(g_index_write_opens == 1);
    assert(find_file_by_name(".plugin_index.bin") >= 0);
    nfc_supported_cards_free(sc);
    assert(g_storage_open_refs == 0);

    // Warm load: 0 ELF loads, 0 index writes!
    reset_counters();
    sc = nfc_supported_cards_alloc(NULL);
    nfc_supported_cards_load_cache(sc);
    assert(g_elf_preload_calls == 0);
    assert(g_elf_map_calls == 0);
    assert(g_index_write_opens == 0);
    assert(g_stat_calls == 4);
    assert(g_timestamp_calls == 4);
    assert(g_live_elfs == 0);

    // Second call in same session is a no-op.
    reset_counters();
    nfc_supported_cards_load_cache(sc);
    assert(g_dir_open_calls == 0);
    assert(g_elf_preload_calls == 0);

    nfc_supported_cards_free(sc);
    assert(g_storage_open_refs == 0);
}

static void test_index_invalidation_add_modify_delete(void) {
    reset_fs();
    add_fake_plugin("card1", 4000, 1001, &card1_plugin);
    add_fake_plugin("card2", 4100, 1002, &card2_plugin);
    add_fake_plugin("card3", 4200, 1003, &card3_plugin);

    // Build initial index.
    NfcSupportedCards* sc = nfc_supported_cards_alloc(NULL);
    nfc_supported_cards_load_cache(sc);
    nfc_supported_cards_free(sc);

    // 1. Add a single new plugin: only 1 ELF load.
    add_fake_plugin("card4", 4300, 1004, &card4_plugin);
    reset_counters();
    sc = nfc_supported_cards_alloc(NULL);
    nfc_supported_cards_load_cache(sc);
    assert(g_elf_preload_calls == 1);
    assert(g_elf_map_calls == 1);
    assert(strcmp(g_last_loaded_plugin, "card4_parser.fal") == 0);
    assert(g_index_write_opens == 1);
    nfc_supported_cards_free(sc);

    // 2. Modify size of card2: only 1 ELF load.
    int idx2 = find_file_by_name("card2_parser.fal");
    assert(idx2 >= 0);
    g_files[idx2].size += 16;
    reset_counters();
    sc = nfc_supported_cards_alloc(NULL);
    nfc_supported_cards_load_cache(sc);
    assert(g_elf_preload_calls == 1);
    assert(g_elf_map_calls == 1);
    assert(strcmp(g_last_loaded_plugin, "card2_parser.fal") == 0);
    assert(g_index_write_opens == 1);
    nfc_supported_cards_free(sc);

    // 3. Modify timestamp of card3: only 1 ELF load.
    int idx3 = find_file_by_name("card3_parser.fal");
    assert(idx3 >= 0);
    g_files[idx3].timestamp += 60;
    reset_counters();
    sc = nfc_supported_cards_alloc(NULL);
    nfc_supported_cards_load_cache(sc);
    assert(g_elf_preload_calls == 1);
    assert(g_elf_map_calls == 1);
    assert(strcmp(g_last_loaded_plugin, "card3_parser.fal") == 0);
    assert(g_index_write_opens == 1);
    nfc_supported_cards_free(sc);

    // 4. Delete card1: 0 ELF loads, index rewritten without card1.
    remove_fake_file("card1_parser.fal");
    reset_counters();
    sc = nfc_supported_cards_alloc(NULL);
    nfc_supported_cards_load_cache(sc);
    assert(g_elf_preload_calls == 0);
    assert(g_elf_map_calls == 0);
    assert(g_index_write_opens == 1);

    // Verify card1 is no longer matched.
    Nfc nfc = {.card_id = 1};
    NfcDevice dev = {.protocol = NfcProtocolMfClassic, .card_id = 0};
    assert(!nfc_supported_cards_read(sc, &dev, &nfc));
    nfc_supported_cards_free(sc);

    // 5. Subsequent warm load: 0 ELF loads, 0 writes.
    reset_counters();
    sc = nfc_supported_cards_alloc(NULL);
    nfc_supported_cards_load_cache(sc);
    assert(g_elf_preload_calls == 0);
    assert(g_index_write_opens == 0);
    nfc_supported_cards_free(sc);
    assert(g_storage_open_refs == 0);
}

static void test_corrupt_and_truncated_index(void) {
    reset_fs();
    add_fake_plugin("card1", 4000, 1001, &card1_plugin);
    add_fake_plugin("card2", 4100, 1002, &card2_plugin);

    NfcSupportedCards* sc = nfc_supported_cards_alloc(NULL);
    nfc_supported_cards_load_cache(sc);
    nfc_supported_cards_free(sc);

    // Corrupt a byte inside the index file.
    int idx = find_file_by_name(".plugin_index.bin");
    assert(idx >= 0 && g_files[idx].data_len > 16);
    g_files[idx].data[g_files[idx].data_len - 1] ^= 0xFF;

    reset_counters();
    sc = nfc_supported_cards_alloc(NULL);
    nfc_supported_cards_load_cache(sc);
    assert(g_elf_preload_calls == 2);
    assert(g_index_write_opens == 1);
    nfc_supported_cards_free(sc);

    // Truncate the index file.
    idx = find_file_by_name(".plugin_index.bin");
    assert(idx >= 0);
    g_files[idx].data_len = 8;
    g_files[idx].size = 8;

    reset_counters();
    sc = nfc_supported_cards_alloc(NULL);
    nfc_supported_cards_load_cache(sc);
    assert(g_elf_preload_calls == 2);
    assert(g_index_write_opens == 1);
    nfc_supported_cards_free(sc);

    // Append trailing garbage byte.
    idx = find_file_by_name(".plugin_index.bin");
    assert(idx >= 0);
    g_files[idx].data[g_files[idx].data_len++] = 0xAA;
    g_files[idx].size = g_files[idx].data_len;

    reset_counters();
    sc = nfc_supported_cards_alloc(NULL);
    nfc_supported_cards_load_cache(sc);
    assert(g_elf_preload_calls == 2);
    assert(g_index_write_opens == 1);
    nfc_supported_cards_free(sc);
    assert(g_storage_open_refs == 0);
}

static void test_readonly_storage_fallback(void) {
    reset_fs();
    add_fake_plugin("card1", 4000, 1001, &card1_plugin);
    g_readonly_fs = true;

    NfcSupportedCards* sc = nfc_supported_cards_alloc(NULL);
    nfc_supported_cards_load_cache(sc);
    assert(g_elf_preload_calls == 1);
    assert(find_file_by_name(".plugin_index.bin") < 0);

    // In-memory metadata still works for read & parse.
    Nfc nfc = {.card_id = 1};
    NfcDevice dev = {.protocol = NfcProtocolMfClassic, .card_id = 0};
    FuriString* parsed = furi_string_alloc();
    assert(nfc_supported_cards_read(sc, &dev, &nfc));
    assert(nfc_supported_cards_parse(sc, &dev, parsed));
    assert(strcmp(furi_string_get_cstr(parsed), "card1") == 0);

    furi_string_free(parsed);
    nfc_supported_cards_free(sc);
    assert(g_live_elfs == 0);
    assert(g_storage_open_refs == 0);
}

static void test_read_parse_reuse_and_no_dir_open(void) {
    reset_fs();
    add_fake_plugin("card1", 4000, 1001, &card1_plugin);
    add_fake_plugin("card2", 4100, 1002, &card2_plugin);
    add_fake_plugin("card3", 4200, 1003, &card3_plugin);

    NfcSupportedCards* sc = nfc_supported_cards_alloc(NULL);
    nfc_supported_cards_load_cache(sc);

    // First scan of card2: read loads card1 (miss), card2 (hit).
    // parse hits card2 immediately from LRU cache with 0 ELF loads!
    reset_counters();
    Nfc nfc = {.card_id = 2};
    NfcDevice dev = {.protocol = NfcProtocolMfClassic, .card_id = 0};
    FuriString* parsed = furi_string_alloc();

    assert(nfc_supported_cards_read(sc, &dev, &nfc));
    assert(g_dir_open_calls == 0);
    assert(g_elf_preload_calls == 2); // card1, then card2
    assert(dev.card_id == 2);

    reset_counters();
    assert(nfc_supported_cards_parse(sc, &dev, parsed));
    assert(g_dir_open_calls == 0);
    assert(g_elf_preload_calls == 0); // Reused from LRU!
    assert(g_elf_map_calls == 0);
    assert(strcmp(furi_string_get_cstr(parsed), "card2") == 0);

    // Second scan of card2: 0 ELF loads in BOTH read and parse!
    reset_counters();
    dev.card_id = 0;
    furi_string_reset(parsed);
    assert(nfc_supported_cards_read(sc, &dev, &nfc));
    assert(nfc_supported_cards_parse(sc, &dev, parsed));
    assert(g_dir_open_calls == 0);
    assert(g_elf_preload_calls == 0);
    assert(g_elf_map_calls == 0);
    assert(strcmp(furi_string_get_cstr(parsed), "card2") == 0);

    furi_string_free(parsed);
    nfc_supported_cards_free(sc);
    assert(g_live_elfs == 0);
    assert(g_storage_open_refs == 0);
}

static void test_unrecognized_card_order_and_no_duplicates(void) {
    reset_fs();
    add_fake_plugin("card1", 4000, 1001, &card1_plugin);
    add_fake_plugin("card2", 4100, 1002, &card2_plugin);
    add_fake_plugin("card3", 4200, 1003, &card3_plugin);

    NfcSupportedCards* sc = nfc_supported_cards_alloc(NULL);
    nfc_supported_cards_load_cache(sc);

    // Match card2 first so LRU has [card2, card1].
    Nfc nfc2 = {.card_id = 2};
    NfcDevice dev = {.protocol = NfcProtocolMfClassic, .card_id = 0};
    assert(nfc_supported_cards_read(sc, &dev, &nfc2));

    // Scan unrecognized card (id 99):
    // Pass 1 (cached MRU->LRU): card2, card1
    // Pass 2 (remaining uncached in index order): card3
    // None should be tried twice.
    reset_counters();
    Nfc nfc_unknown = {.card_id = 99};
    dev.card_id = 0;
    assert(!nfc_supported_cards_read(sc, &dev, &nfc_unknown));
    assert(g_dir_open_calls == 0);
    assert(g_elf_preload_calls == 1); // Only card3 needed loading
    assert(g_eval_trace_len == 3);
    assert(strcmp(g_eval_trace[0], "card2:verify") == 0);
    assert(strcmp(g_eval_trace[1], "card1:verify") == 0);
    assert(strcmp(g_eval_trace[2], "card3:verify") == 0);

    nfc_supported_cards_free(sc);
    assert(g_live_elfs == 0);
    assert(g_storage_open_refs == 0);
}

static void test_lru_capacity_eviction(void) {
    reset_fs();
    add_fake_plugin("card1", 4000, 1001, &card1_plugin);
    add_fake_plugin("card2", 4100, 1002, &card2_plugin);
    add_fake_plugin("card3", 4200, 1003, &card3_plugin);
    add_fake_plugin("card4", 4300, 1004, &card4_plugin);
    add_fake_plugin("card5", 4400, 1005, &card5_plugin);

    NfcSupportedCards* sc = nfc_supported_cards_alloc(NULL);
    nfc_supported_cards_load_cache(sc);

    // Scan card5: loads card1, card2, card3, card4, card5 sequentially.
    // LRU capacity is 4, so card1 must be evicted when card5 is loaded.
    reset_counters();
    Nfc nfc5 = {.card_id = 5};
    NfcDevice dev = {.protocol = NfcProtocolMfClassic, .card_id = 0};
    assert(nfc_supported_cards_read(sc, &dev, &nfc5));
    assert(g_max_live_elfs == 4);
    assert(g_live_elfs == 4);

    // card5, card4, card3, card2 should all be cache hits (0 ELF loads).
    reset_counters();
    FuriString* parsed = furi_string_alloc();
    dev.card_id = 2;
    assert(nfc_supported_cards_parse(sc, &dev, parsed));
    assert(g_elf_preload_calls == 0);

    // card1 was evicted, so parsing card1 must reload 1 ELF (evicting LRU = card3).
    reset_counters();
    dev.card_id = 1;
    assert(nfc_supported_cards_parse(sc, &dev, parsed));
    assert(g_elf_preload_calls == 1);
    assert(g_live_elfs == 4);

    furi_string_free(parsed);
    nfc_supported_cards_free(sc);
    assert(g_live_elfs == 0);
    assert(g_storage_open_refs == 0);
}

static void test_low_memory_eviction(void) {
    reset_fs();
    add_fake_plugin("card1", 4000, 1001, &card1_plugin);
    add_fake_plugin("card2", 4100, 1002, &card2_plugin);
    add_fake_plugin("card3", 4200, 1003, &card3_plugin);

    NfcSupportedCards* sc = nfc_supported_cards_alloc(NULL);
    nfc_supported_cards_load_cache(sc);

    // Reserve is 28 KiB, each ELF costs 8 KiB.
    // With 40 KiB free: 1 ELF leaves 32 KiB (>= 28 KiB), 2 ELFs would leave 24 KiB (< 28 KiB).
    // So at most 1 ELF can remain cached after each load.
    g_free_heap = 40 * 1024U;
    reset_counters();
    FuriString* parsed = furi_string_alloc();
    NfcDevice dev = {.protocol = NfcProtocolMfClassic, .card_id = 3};
    assert(nfc_supported_cards_parse(sc, &dev, parsed));
    assert(strcmp(furi_string_get_cstr(parsed), "card3") == 0);
    assert(g_live_elfs == 1);
    assert(g_free_heap >= 28 * 1024U);

    // Now drop free heap below reserve (20 KiB total even with 1 ELF loaded -> 28 KiB when 0).
    // With 20 KiB free before call: loading card1 must evict card3 BEFORE loading card1,
    // run card1:parse, and then evict card1 afterwards because heap < 28 KiB.
    g_free_heap = 20 * 1024U;
    reset_counters();
    dev.card_id = 1;
    assert(nfc_supported_cards_parse(sc, &dev, parsed));
    assert(strcmp(furi_string_get_cstr(parsed), "card1") == 0);
    assert(g_live_elfs == 0);
    assert(g_free_heap == 28 * 1024U); // card3's 8 KiB was reclaimed, card1 also reclaimed

    furi_string_free(parsed);
    nfc_supported_cards_free(sc);
    assert(g_live_elfs == 0);
    assert(g_storage_open_refs == 0);
}

static void test_invalid_abi_and_empty_dir(void) {
    reset_fs();
    add_fake_plugin("good", 4000, 1001, &card1_plugin);
    add_fake_plugin("bad_ver", 4000, 1002, &card2_plugin);
    add_fake_plugin("bad_appid", 4000, 1003, &card3_plugin);
    add_fake_plugin("not_plugin", 4000, 1004, &card4_plugin);

    int idx_ver = find_file_by_name("bad_ver_parser.fal");
    g_files[idx_ver].descriptor.ep_api_version = 99;
    int idx_appid = find_file_by_name("bad_appid_parser.fal");
    g_files[idx_appid].descriptor.appid = "WrongAppId";
    int idx_np = find_file_by_name("not_plugin_parser.fal");
    g_files[idx_np].is_plugin_flag = false;

    NfcSupportedCards* sc = nfc_supported_cards_alloc(NULL);
    nfc_supported_cards_load_cache(sc);
    assert(g_live_elfs == 0);

    // Only "good" (card1) should be usable.
    FuriString* parsed = furi_string_alloc();
    NfcDevice dev = {.protocol = NfcProtocolMfClassic, .card_id = 1};
    assert(nfc_supported_cards_parse(sc, &dev, parsed));
    assert(strcmp(furi_string_get_cstr(parsed), "card1") == 0);

    dev.card_id = 2;
    assert(!nfc_supported_cards_parse(sc, &dev, parsed));
    nfc_supported_cards_free(sc);

    // Deleting all plugins removes stale index file.
    remove_fake_file("good_parser.fal");
    remove_fake_file("bad_ver_parser.fal");
    remove_fake_file("bad_appid_parser.fal");
    remove_fake_file("not_plugin_parser.fal");
    sc = nfc_supported_cards_alloc(NULL);
    nfc_supported_cards_load_cache(sc);
    assert(find_file_by_name(".plugin_index.bin") < 0);
    assert(!nfc_supported_cards_parse(sc, &dev, parsed));
    nfc_supported_cards_free(sc);

    // Missing plugins directory fails gracefully.
    reset_fs();
    g_dir_missing = true;
    sc = nfc_supported_cards_alloc(NULL);
    nfc_supported_cards_load_cache(sc);
    reset_counters();
    assert(!nfc_supported_cards_parse(sc, &dev, parsed));
    assert(g_dir_open_calls == 0);
    nfc_supported_cards_free(sc);

    furi_string_free(parsed);
    assert(g_live_elfs == 0);
    assert(g_storage_open_refs == 0);
}

int main(void) {
    test_cold_and_warm_index();
    test_index_invalidation_add_modify_delete();
    test_corrupt_and_truncated_index();
    test_readonly_storage_fallback();
    test_read_parse_reuse_and_no_dir_open();
    test_unrecognized_card_order_and_no_duplicates();
    test_lru_capacity_eviction();
    test_low_memory_eviction();
    test_invalid_abi_and_empty_dir();
    printf("nfc_supported_cards: all tests passed\n");
    return 0;
}
