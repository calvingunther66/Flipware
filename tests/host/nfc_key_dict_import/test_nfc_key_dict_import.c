#include "nfc_app_i.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_FILES 8
#define MAX_PATH  256

const Icon I_Keychain_39x36 = {.dummy = 1};
const Icon I_WarningDolphinFlip_45x42 = {.dummy = 2};
const NotificationSequence sequence_success = {.id = 1};
const NotificationSequence sequence_error = {.id = 2};

typedef struct {
    bool used;
    bool open;
    char path[MAX_PATH];
    uint8_t* data;
    size_t size;
    size_t cap;
} MemFile;

struct Storage {
    MemFile files[MAX_FILES];
    int record_open_count;
    bool fail_writes;
    bool fail_open;
    size_t fail_write_after_calls;
    size_t open_calls;
    size_t read_calls;
    size_t bytes_read;
    size_t write_calls;
    size_t bytes_written;
};

struct File {
    Storage* storage;
    MemFile* mem;
    size_t pos;
    FS_AccessMode access_mode;
    bool open;
    FS_Error error;
};

struct ViewDispatcher {
    uint32_t current_view;
    uint32_t switch_count;
    uint32_t last_custom_event;
    uint32_t custom_event_count;
};

struct SceneManager {
    uint32_t prev_scene_calls;
};

struct NotificationApp {
    uint32_t success_count;
    uint32_t error_count;
};

struct Popup {
    const Icon* icon;
    char header[64];
    char text[128];
    uint32_t timeout_ms;
    bool timeout_enabled;
    void* context;
    PopupCallback callback;
    uint32_t reset_count;
};

struct NfcDevice {
    MfClassicData mfc_data;
};

static Storage* g_storage = NULL;
static uint32_t g_dolphin_key_add_count = 0;

size_t memmgr_heap_get_max_free_block(void) {
    return 65536;
}

void* furi_record_open(const char* name) {
    assert(strcmp(name, RECORD_STORAGE) == 0);
    assert(g_storage != NULL);
    g_storage->record_open_count++;
    return g_storage;
}

void furi_record_close(const char* name) {
    assert(strcmp(name, RECORD_STORAGE) == 0);
    assert(g_storage != NULL);
    assert(g_storage->record_open_count > 0);
    g_storage->record_open_count--;
}

static Storage* mock_storage_alloc(void) {
    return calloc(1, sizeof(Storage));
}

static void mock_storage_free(Storage* storage) {
    assert(storage->record_open_count == 0);
    for(size_t i = 0; i < MAX_FILES; i++) {
        free(storage->files[i].data);
    }
    free(storage);
}

static MemFile* mock_storage_find(Storage* storage, const char* path) {
    for(size_t i = 0; i < MAX_FILES; i++) {
        if(storage->files[i].used && strcmp(storage->files[i].path, path) == 0) {
            return &storage->files[i];
        }
    }
    return NULL;
}

static MemFile* mock_storage_create(Storage* storage, const char* path) {
    for(size_t i = 0; i < MAX_FILES; i++) {
        if(!storage->files[i].used) {
            storage->files[i].used = true;
            storage->files[i].open = false;
            strncpy(storage->files[i].path, path, MAX_PATH - 1);
            storage->files[i].path[MAX_PATH - 1] = '\0';
            storage->files[i].data = NULL;
            storage->files[i].size = 0;
            storage->files[i].cap = 0;
            return &storage->files[i];
        }
    }
    return NULL;
}

static void mock_storage_seed(Storage* storage, const char* path, const char* content) {
    MemFile* f = mock_storage_find(storage, path);
    if(!f) f = mock_storage_create(storage, path);
    assert(f != NULL);
    free(f->data);
    size_t len = strlen(content);
    f->data = len ? malloc(len) : NULL;
    if(len) memcpy(f->data, content, len);
    f->size = len;
    f->cap = len;
    f->open = false;
}

static void mock_storage_clear_all(Storage* storage) {
    for(size_t i = 0; i < MAX_FILES; i++) {
        assert(!storage->files[i].open);
        free(storage->files[i].data);
        memset(&storage->files[i], 0, sizeof(storage->files[i]));
    }
    storage->fail_writes = false;
    storage->fail_open = false;
    storage->fail_write_after_calls = 0;
    storage->open_calls = 0;
    storage->read_calls = 0;
    storage->bytes_read = 0;
    storage->write_calls = 0;
    storage->bytes_written = 0;
}

File* storage_file_alloc(Storage* storage) {
    File* file = calloc(1, sizeof(File));
    file->storage = storage;
    return file;
}

void storage_file_free(File* file) {
    if(file && file->open && file->mem) {
        file->mem->open = false;
    }
    free(file);
}

bool storage_file_open(
    File* file,
    const char* path,
    FS_AccessMode access_mode,
    FS_OpenMode open_mode) {
    file->storage->open_calls++;
    if(file->storage->fail_open) {
        file->error = FSE_DENIED;
        file->open = false;
        file->mem = NULL;
        return false;
    }

    MemFile* f = mock_storage_find(file->storage, path);
    if(f && f->open) {
        file->error = FSE_ALREADY_OPEN;
        return false;
    }
    if(!f) {
        if(open_mode == FSOM_OPEN_EXISTING) {
            file->error = FSE_NOT_EXIST;
            return false;
        }
        f = mock_storage_create(file->storage, path);
        if(!f) {
            file->error = FSE_INTERNAL;
            return false;
        }
    } else if(open_mode == FSOM_CREATE_ALWAYS) {
        f->size = 0;
    }

    f->open = true;
    file->mem = f;
    file->access_mode = access_mode;
    file->pos = (open_mode == FSOM_OPEN_APPEND) ? f->size : 0;
    file->open = true;
    file->error = FSE_OK;
    return true;
}

bool storage_file_close(File* file) {
    if(file->open && file->mem) {
        file->mem->open = false;
    }
    file->open = false;
    file->mem = NULL;
    return true;
}

FS_Error storage_file_get_error(File* file) {
    return file->error;
}

bool storage_file_eof(File* file) {
    if(!file->open || !file->mem) return true;
    return file->pos >= file->mem->size;
}

bool storage_file_seek(File* file, uint32_t offset, bool from_start) {
    if(!file->open || !file->mem) return false;
    size_t target = from_start ? (size_t)offset : (file->pos + (size_t)offset);
    if(target > file->mem->size) {
        target = file->mem->size;
    }
    file->pos = target;
    return true;
}

uint64_t storage_file_tell(File* file) {
    if(!file->open) return 0;
    return file->pos;
}

uint64_t storage_file_size(File* file) {
    if(!file->open || !file->mem) return 0;
    return file->mem->size;
}

bool storage_file_truncate(File* file) {
    if(!file->open || !file->mem || (file->access_mode & FSAM_WRITE) == 0) return false;
    file->mem->size = file->pos;
    return true;
}

size_t storage_file_read(File* file, void* buff, size_t bytes_to_read) {
    file->storage->read_calls++;
    if(!file->open || !file->mem) return 0;
    size_t avail = (file->pos < file->mem->size) ? (file->mem->size - file->pos) : 0;
    size_t n = (bytes_to_read < avail) ? bytes_to_read : avail;
    if(n > 0) {
        memcpy(buff, file->mem->data + file->pos, n);
        file->pos += n;
        file->storage->bytes_read += n;
    }
    return n;
}

size_t storage_file_write(File* file, const void* buff, size_t bytes_to_write) {
    file->storage->write_calls++;
    if(file->storage->fail_writes ||
       (file->storage->fail_write_after_calls > 0 &&
        file->storage->write_calls > file->storage->fail_write_after_calls)) {
        file->error = FSE_DENIED;
        return 0;
    }
    if(!file->open || !file->mem || (file->access_mode & FSAM_WRITE) == 0) {
        file->error = FSE_DENIED;
        return 0;
    }
    size_t end = file->pos + bytes_to_write;
    if(end > file->mem->cap) {
        size_t new_cap = file->mem->cap ? file->mem->cap : 64;
        while(new_cap < end)
            new_cap *= 2;
        uint8_t* next = realloc(file->mem->data, new_cap);
        assert(next != NULL);
        file->mem->data = next;
        file->mem->cap = new_cap;
    }
    memcpy(file->mem->data + file->pos, buff, bytes_to_write);
    file->pos += bytes_to_write;
    file->storage->bytes_written += bytes_to_write;
    if(file->pos > file->mem->size) {
        file->mem->size = file->pos;
    }
    return bytes_to_write;
}

FS_Error storage_common_stat(Storage* storage, const char* path, FileInfo* fileinfo) {
    MemFile* f = mock_storage_find(storage, path);
    if(!f) return FSE_NOT_EXIST;
    if(fileinfo) {
        fileinfo->flags = 0;
        fileinfo->size = f->size;
    }
    return FSE_OK;
}

FS_Error storage_common_remove(Storage* storage, const char* path) {
    MemFile* f = mock_storage_find(storage, path);
    if(!f) return FSE_NOT_EXIST;
    assert(!f->open);
    free(f->data);
    memset(f, 0, sizeof(*f));
    return FSE_OK;
}

FS_Error storage_common_rename(Storage* storage, const char* old_path, const char* new_path) {
    (void)storage;
    (void)old_path;
    (void)new_path;
    return FSE_NOT_IMPLEMENTED;
}

FS_Error storage_common_copy(Storage* storage, const char* old_path, const char* new_path) {
    (void)storage;
    (void)old_path;
    (void)new_path;
    return FSE_NOT_IMPLEMENTED;
}

bool storage_get_next_filename(
    Storage* storage,
    const char* dirname,
    const char* filename,
    const char* fileextension,
    void* nextfilename,
    uint8_t max_len) {
    (void)storage;
    (void)dirname;
    (void)filename;
    (void)fileextension;
    (void)nextfilename;
    (void)max_len;
    return false;
}

/* MIFARE Classic sector helpers matching lib/nfc/protocols/mf_classic/mf_classic.c */

uint8_t mf_classic_get_total_sectors_num(MfClassicType type) {
    switch(type) {
    case MfClassicTypeMini:
        return 5;
    case MfClassicType1k:
        return 16;
    case MfClassicType4k:
        return 40;
    default:
        assert(false);
        return 0;
    }
}

static uint8_t mf_classic_get_sector_trailer_num_by_sector(uint8_t sector) {
    if(sector < 32) {
        return sector * 4 + 3;
    }
    return 32 * 4 + (sector - 32) * 16 + 15;
}

MfClassicSectorTrailer*
    mf_classic_get_sector_trailer_by_sector(const MfClassicData* data, uint8_t sector_num) {
    uint8_t block_num = mf_classic_get_sector_trailer_num_by_sector(sector_num);
    return (MfClassicSectorTrailer*)&data->block[block_num];
}

/* NFC app / GUI stubs */

static const NfcKeyDict g_mfc_dict = {
    .title = "MIFARE Classic Keys",
    .system_path = NFC_APP_MF_CLASSIC_DICT_SYSTEM_PATH,
    .user_path = NFC_APP_MF_CLASSIC_DICT_USER_PATH,
    .key_size = sizeof(MfClassicKey),
};

const NfcKeyDict* nfc_key_dict(NfcKeyDictType type) {
    assert(type == NfcKeyDictTypeMfClassic);
    return &g_mfc_dict;
}

const void* nfc_device_get_data(const NfcDevice* instance, NfcProtocol protocol) {
    assert(protocol == NfcProtocolMfClassic);
    return &instance->mfc_data;
}

void nfc_text_store_set(NfcApp* nfc, const char* text, ...) {
    va_list args;
    va_start(args, text);
    vsnprintf(nfc->text_store, sizeof(nfc->text_store), text, args);
    va_end(args);
}

void nfc_text_store_clear(NfcApp* nfc) {
    memset(nfc->text_store, 0, sizeof(nfc->text_store));
}

void dolphin_deed(DolphinDeed deed) {
    if(deed == DolphinDeedNfcKeyAdd) {
        g_dolphin_key_add_count++;
    }
}

void notification_message(NotificationApp* app, const NotificationSequence* sequence) {
    if(sequence == &sequence_success) {
        app->success_count++;
    } else if(sequence == &sequence_error) {
        app->error_count++;
    }
}

bool scene_manager_previous_scene(SceneManager* scene_manager) {
    scene_manager->prev_scene_calls++;
    return true;
}

void view_dispatcher_send_custom_event(ViewDispatcher* view_dispatcher, uint32_t event) {
    view_dispatcher->last_custom_event = event;
    view_dispatcher->custom_event_count++;
}

void view_dispatcher_switch_to_view(ViewDispatcher* view_dispatcher, uint32_t view_id) {
    view_dispatcher->current_view = view_id;
    view_dispatcher->switch_count++;
}

void popup_set_icon(Popup* popup, uint8_t x, uint8_t y, const Icon* icon) {
    (void)x;
    (void)y;
    popup->icon = icon;
}

void popup_set_header(
    Popup* popup,
    const char* text,
    uint8_t x,
    uint8_t y,
    Align horizontal,
    Align vertical) {
    (void)x;
    (void)y;
    (void)horizontal;
    (void)vertical;
    snprintf(popup->header, sizeof(popup->header), "%s", text ? text : "");
}

void popup_set_text(
    Popup* popup,
    const char* text,
    uint8_t x,
    uint8_t y,
    Align horizontal,
    Align vertical) {
    (void)x;
    (void)y;
    (void)horizontal;
    (void)vertical;
    snprintf(popup->text, sizeof(popup->text), "%s", text ? text : "");
}

void popup_set_timeout(Popup* popup, uint32_t timeout_in_ms) {
    popup->timeout_ms = timeout_in_ms;
}

void popup_set_context(Popup* popup, void* context) {
    popup->context = context;
}

void popup_set_callback(Popup* popup, PopupCallback callback) {
    popup->callback = callback;
}

void popup_enable_timeout(Popup* popup) {
    popup->timeout_enabled = true;
}

void popup_reset(Popup* popup) {
    uint32_t resets = popup->reset_count + 1;
    memset(popup, 0, sizeof(*popup));
    popup->reset_count = resets;
}

/* Test helpers */

typedef struct {
    NfcApp app;
    ViewDispatcher view_dispatcher;
    SceneManager scene_manager;
    NotificationApp notifications;
    Popup popup;
    NfcDevice nfc_device;
} TestHarness;

static void harness_init(TestHarness* h, MfClassicType type) {
    memset(h, 0, sizeof(*h));
    h->app.view_dispatcher = &h->view_dispatcher;
    h->app.scene_manager = &h->scene_manager;
    h->app.notifications = &h->notifications;
    h->app.popup = &h->popup;
    h->app.nfc_device = &h->nfc_device;
    h->nfc_device.mfc_data.type = type;
    g_dolphin_key_add_count = 0;
}

static void set_sector_key(
    MfClassicData* data,
    uint8_t sector,
    bool is_key_b,
    const uint8_t key[MF_CLASSIC_KEY_SIZE]) {
    MfClassicSectorTrailer* tr = mf_classic_get_sector_trailer_by_sector(data, sector);
    if(is_key_b) {
        memcpy(tr->key_b.data, key, MF_CLASSIC_KEY_SIZE);
        data->key_b_mask |= (1ULL << sector);
    } else {
        memcpy(tr->key_a.data, key, MF_CLASSIC_KEY_SIZE);
        data->key_a_mask |= (1ULL << sector);
    }
}

static void test_import_unique_and_deduplicate(void) {
    mock_storage_clear_all(g_storage);
    // Pre-populate user dict with one existing key
    mock_storage_seed(g_storage, NFC_APP_MF_CLASSIC_DICT_USER_PATH, "A0A1A2A3A4A5\n");

    TestHarness h;
    harness_init(&h, MfClassicType4k);

    const uint8_t k_existing[6] = {0xA0, 0xA1, 0xA2, 0xA3, 0xA4, 0xA5};
    const uint8_t k_new1[6] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
    const uint8_t k_new2[6] = {0xDE, 0xAD, 0xBE, 0xEF, 0xCA, 0xFE};
    const uint8_t k_high_sector[6] = {0x99, 0x88, 0x77, 0x66, 0x55, 0x44};

    // Sector 0: Key A already in dict, Key B new
    set_sector_key(&h.nfc_device.mfc_data, 0, false, k_existing);
    set_sector_key(&h.nfc_device.mfc_data, 0, true, k_new1);
    // Sector 1: Key A and Key B both duplicate k_new1
    set_sector_key(&h.nfc_device.mfc_data, 1, false, k_new1);
    set_sector_key(&h.nfc_device.mfc_data, 1, true, k_new1);
    // Sector 2: Key A new, Key B same as Key A
    set_sector_key(&h.nfc_device.mfc_data, 2, false, k_new2);
    set_sector_key(&h.nfc_device.mfc_data, 2, true, k_new2);
    // Sector 39 (4K high sector, bit >= 32): unique Key B
    set_sector_key(&h.nfc_device.mfc_data, 39, true, k_high_sector);

    nfc_scene_key_dict_import_on_enter(&h.app);

    assert(h.scene_manager.prev_scene_calls == 0);
    assert(h.notifications.error_count == 0);
    assert(h.notifications.success_count == 1);
    assert(g_dolphin_key_add_count == 1);
    assert(h.view_dispatcher.current_view == NfcViewPopup);
    assert(strcmp(h.popup.header, "Keys Saved") == 0);
    assert(strcmp(h.popup.text, "3 keys added\nto user dict") == 0);
    assert(h.popup.timeout_enabled);
    assert(h.popup.timeout_ms == 1500);
    assert(h.popup.callback != NULL);

    // Verify user dict file contents and first-seen sector order via KeysDict
    KeysDict* dict =
        keys_dict_alloc(NFC_APP_MF_CLASSIC_DICT_USER_PATH, KeysDictModeOpenExisting, 6);
    assert(keys_dict_get_total_keys(dict) == 4);
    uint8_t read_key[6];
    assert(keys_dict_rewind(dict));
    assert(keys_dict_get_next_key(dict, read_key, 6) && memcmp(read_key, k_existing, 6) == 0);
    assert(keys_dict_get_next_key(dict, read_key, 6) && memcmp(read_key, k_new1, 6) == 0);
    assert(keys_dict_get_next_key(dict, read_key, 6) && memcmp(read_key, k_new2, 6) == 0);
    assert(keys_dict_get_next_key(dict, read_key, 6) && memcmp(read_key, k_high_sector, 6) == 0);
    assert(!keys_dict_get_next_key(dict, read_key, 6));
    keys_dict_free(dict);

    // Trigger popup timeout callback and event handling
    h.popup.callback(h.popup.context);
    assert(h.view_dispatcher.custom_event_count == 1);
    assert(h.view_dispatcher.last_custom_event == NfcCustomEventViewExit);

    SceneManagerEvent ev = {
        .type = SceneManagerEventTypeCustom,
        .event = NfcCustomEventViewExit,
    };
    assert(nfc_scene_key_dict_import_on_event(&h.app, ev));
    assert(h.scene_manager.prev_scene_calls == 1);

    nfc_scene_key_dict_import_on_exit(&h.app);
    assert(h.popup.reset_count == 1);
    assert(h.app.text_store[0] == '\0');
    assert(g_storage->record_open_count == 0);

    printf("PASS test_import_unique_and_deduplicate\n");
}

static void test_import_single_key_grammar(void) {
    mock_storage_clear_all(g_storage);

    TestHarness h;
    harness_init(&h, MfClassicType1k);

    const uint8_t k_only[6] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06};
    set_sector_key(&h.nfc_device.mfc_data, 3, false, k_only);

    nfc_scene_key_dict_import_on_enter(&h.app);

    assert(strcmp(h.popup.header, "Keys Saved") == 0);
    assert(strcmp(h.popup.text, "1 key added\nto user dict") == 0);
    assert(h.notifications.success_count == 1);
    assert(g_dolphin_key_add_count == 1);

    nfc_scene_key_dict_import_on_exit(&h.app);
    assert(g_storage->record_open_count == 0);

    printf("PASS test_import_single_key_grammar\n");
}

static void test_import_zero_recovered_keys(void) {
    mock_storage_clear_all(g_storage);

    TestHarness h;
    harness_init(&h, MfClassicType1k);

    nfc_scene_key_dict_import_on_enter(&h.app);

    assert(g_storage->open_calls == 0);
    assert(g_storage->read_calls == 0);
    assert(g_storage->bytes_read == 0);
    assert(g_storage->write_calls == 0);
    assert(h.scene_manager.prev_scene_calls == 0);
    assert(h.notifications.error_count == 0);
    assert(h.notifications.success_count == 0);
    assert(g_dolphin_key_add_count == 0);
    assert(h.view_dispatcher.current_view == NfcViewPopup);
    assert(strcmp(h.popup.header, "No New Keys") == 0);
    assert(strcmp(h.popup.text, "0 keys added\nto user dict") == 0);

    nfc_scene_key_dict_import_on_exit(&h.app);
    assert(g_storage->record_open_count == 0);

    printf("PASS test_import_zero_recovered_keys\n");
}

static void test_import_storage_write_failure(void) {
    mock_storage_clear_all(g_storage);
    g_storage->fail_writes = true;

    TestHarness h;
    harness_init(&h, MfClassicType1k);

    const uint8_t k1[6] = {0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF};
    const uint8_t k2[6] = {0x12, 0x34, 0x56, 0x78, 0x9A, 0xBC};
    set_sector_key(&h.nfc_device.mfc_data, 0, false, k1);

    nfc_scene_key_dict_import_on_enter(&h.app);

    assert(h.notifications.error_count == 1);
    assert(h.notifications.success_count == 0);
    assert(g_dolphin_key_add_count == 0);
    assert(h.scene_manager.prev_scene_calls == 0);
    assert(h.view_dispatcher.switch_count == 1);
    assert(h.view_dispatcher.current_view == NfcViewPopup);
    assert(h.popup.icon == &I_WarningDolphinFlip_45x42);
    assert(strcmp(h.popup.header, "Dict Save Failed") == 0);
    assert(strcmp(h.popup.text, "SD write error\n0 keys added") == 0);
    assert(h.popup.timeout_enabled);
    assert(h.popup.timeout_ms == 2000);
    assert(h.popup.callback != NULL);

    // Timeout callback returns to previous scene
    h.popup.callback(h.popup.context);
    assert(h.view_dispatcher.last_custom_event == NfcCustomEventViewExit);
    SceneManagerEvent ev = {
        .type = SceneManagerEventTypeCustom,
        .event = NfcCustomEventViewExit,
    };
    assert(nfc_scene_key_dict_import_on_event(&h.app, ev));
    assert(h.scene_manager.prev_scene_calls == 1);
    nfc_scene_key_dict_import_on_exit(&h.app);
    assert(g_storage->record_open_count == 0);

    // Partial write failure: first key succeeds, second key fails on write
    mock_storage_clear_all(g_storage);
    g_storage->fail_write_after_calls = 1;
    harness_init(&h, MfClassicType1k);
    set_sector_key(&h.nfc_device.mfc_data, 0, false, k1);
    set_sector_key(&h.nfc_device.mfc_data, 0, true, k2);

    nfc_scene_key_dict_import_on_enter(&h.app);

    assert(h.notifications.error_count == 1);
    assert(h.notifications.success_count == 0);
    assert(g_dolphin_key_add_count == 0);
    assert(h.scene_manager.prev_scene_calls == 0);
    assert(h.view_dispatcher.current_view == NfcViewPopup);
    assert(strcmp(h.popup.header, "Dict Save Failed") == 0);
    assert(strcmp(h.popup.text, "SD write error\n1 key added") == 0);
    nfc_scene_key_dict_import_on_exit(&h.app);
    assert(g_storage->record_open_count == 0);

    // Also test open failure (e.g. missing /ext/nfc/assets or read-only SD)
    mock_storage_clear_all(g_storage);
    g_storage->fail_open = true;
    harness_init(&h, MfClassicType1k);
    set_sector_key(&h.nfc_device.mfc_data, 0, false, k1);

    nfc_scene_key_dict_import_on_enter(&h.app);

    assert(h.notifications.error_count == 1);
    assert(h.notifications.success_count == 0);
    assert(h.scene_manager.prev_scene_calls == 0);
    assert(h.view_dispatcher.switch_count == 1);
    assert(h.view_dispatcher.current_view == NfcViewPopup);
    assert(strcmp(h.popup.header, "Dict Save Failed") == 0);
    assert(strcmp(h.popup.text, "SD write error\n0 keys added") == 0);
    nfc_scene_key_dict_import_on_exit(&h.app);
    assert(g_storage->record_open_count == 0);

    printf("PASS test_import_storage_write_failure\n");
}

static void test_import_case_insensitive_hex_matching(void) {
    mock_storage_clear_all(g_storage);
    mock_storage_seed(
        g_storage,
        NFC_APP_MF_CLASSIC_DICT_USER_PATH,
        "# User dictionary with lowercase and mixed-case hex\n"
        "\n"
        "a0a1a2a3a4a5\n"
        "deAdBeEfCaFe\n");

    TestHarness h;
    harness_init(&h, MfClassicType1k);

    const uint8_t k_lower[6] = {0xA0, 0xA1, 0xA2, 0xA3, 0xA4, 0xA5};
    const uint8_t k_mixed[6] = {0xDE, 0xAD, 0xBE, 0xEF, 0xCA, 0xFE};
    const uint8_t k_fresh[6] = {0x12, 0x34, 0x56, 0x78, 0x9A, 0xBC};

    set_sector_key(&h.nfc_device.mfc_data, 0, false, k_lower);
    set_sector_key(&h.nfc_device.mfc_data, 0, true, k_mixed);
    set_sector_key(&h.nfc_device.mfc_data, 1, false, k_fresh);

    nfc_scene_key_dict_import_on_enter(&h.app);

    assert(h.scene_manager.prev_scene_calls == 0);
    assert(h.notifications.error_count == 0);
    assert(h.notifications.success_count == 1);
    assert(g_dolphin_key_add_count == 1);
    assert(strcmp(h.popup.header, "Keys Saved") == 0);
    assert(strcmp(h.popup.text, "1 key added\nto user dict") == 0);

    KeysDict* dict =
        keys_dict_alloc(NFC_APP_MF_CLASSIC_DICT_USER_PATH, KeysDictModeOpenExisting, 6);
    assert(keys_dict_get_total_keys(dict) == 3);
    uint8_t read_key[6];
    assert(keys_dict_rewind(dict));
    assert(keys_dict_get_next_key(dict, read_key, 6) && memcmp(read_key, k_lower, 6) == 0);
    assert(keys_dict_get_next_key(dict, read_key, 6) && memcmp(read_key, k_mixed, 6) == 0);
    assert(keys_dict_get_next_key(dict, read_key, 6) && memcmp(read_key, k_fresh, 6) == 0);
    assert(!keys_dict_get_next_key(dict, read_key, 6));
    keys_dict_free(dict);

    nfc_scene_key_dict_import_on_exit(&h.app);
    assert(g_storage->record_open_count == 0);

    printf("PASS test_import_case_insensitive_hex_matching\n");
}

static char* build_large_dict_content(size_t num_keys, size_t* out_len) {
    // Each key line is 12 hex chars + '\n' = 13 bytes
    const size_t line_len = 13;
    size_t total = num_keys * line_len;
    char* buf = malloc(total + 1);
    assert(buf != NULL);
    for(size_t i = 0; i < num_keys; i++) {
        // Distinct keys with prefix 0x10 so card keys with prefix 0x80 never collide
        int written = snprintf(
            buf + i * line_len,
            line_len + 1,
            "10%02X%02X%02X%02X%02X\n",
            (unsigned)((i >> 16) & 0xFF),
            (unsigned)((i >> 8) & 0xFF),
            (unsigned)(i & 0xFF),
            (unsigned)((i * 7 + 3) & 0xFF),
            (unsigned)((i * 13 + 5) & 0xFF));
        assert(written == (int)line_len);
    }
    if(out_len) *out_len = total;
    return buf;
}

static void make_dict_key_bytes(size_t i, uint8_t out[MF_CLASSIC_KEY_SIZE]) {
    out[0] = 0x10;
    out[1] = (uint8_t)((i >> 16) & 0xFF);
    out[2] = (uint8_t)((i >> 8) & 0xFF);
    out[3] = (uint8_t)(i & 0xFF);
    out[4] = (uint8_t)((i * 7 + 3) & 0xFF);
    out[5] = (uint8_t)((i * 13 + 5) & 0xFF);
}

static void test_import_all_present_early_exit(void) {
    mock_storage_clear_all(g_storage);

    size_t dict_size = 0;
    char* dict_content = build_large_dict_content(2000, &dict_size);
    mock_storage_seed(g_storage, NFC_APP_MF_CLASSIC_DICT_USER_PATH, dict_content);
    free(dict_content);

    TestHarness h;
    harness_init(&h, MfClassicType4k);

    // Place 4 unique keys that all exist in the first 5 lines of the 2,000-key dictionary,
    // repeated across multiple sectors.
    uint8_t k0[6], k1[6], k2[6], k3[6];
    make_dict_key_bytes(0, k0);
    make_dict_key_bytes(1, k1);
    make_dict_key_bytes(2, k2);
    make_dict_key_bytes(4, k3);

    set_sector_key(&h.nfc_device.mfc_data, 0, false, k0);
    set_sector_key(&h.nfc_device.mfc_data, 0, true, k1);
    set_sector_key(&h.nfc_device.mfc_data, 1, false, k2);
    set_sector_key(&h.nfc_device.mfc_data, 1, true, k3);
    set_sector_key(&h.nfc_device.mfc_data, 20, false, k0);
    set_sector_key(&h.nfc_device.mfc_data, 39, true, k3);

    nfc_scene_key_dict_import_on_enter(&h.app);

    assert(h.scene_manager.prev_scene_calls == 0);
    assert(h.notifications.error_count == 0);
    assert(h.notifications.success_count == 0);
    assert(g_dolphin_key_add_count == 0);
    assert(h.view_dispatcher.current_view == NfcViewPopup);
    assert(strcmp(h.popup.header, "No New Keys") == 0);
    assert(strcmp(h.popup.text, "0 keys added\nto user dict") == 0);
    assert(g_storage->open_calls == 1);
    assert(g_storage->write_calls == 0);
    // 1 open count scan (dict_size + 1 trailing newline check) + tiny partial scan (1 buffer chunk)
    // Must exit well before scanning the entire second pass.
    assert(g_storage->bytes_read < dict_size + 4096);

    nfc_scene_key_dict_import_on_exit(&h.app);
    assert(g_storage->record_open_count == 0);

    printf(
        "PASS test_import_all_present_early_exit (bytes_read=%zu vs full_2_scans=%zu)\n",
        g_storage->bytes_read,
        dict_size * 2);
}

static void test_import_partial_write_error_mid_batch(void) {
    mock_storage_clear_all(g_storage);
    mock_storage_seed(g_storage, NFC_APP_MF_CLASSIC_DICT_USER_PATH, "A0A1A2A3A4A5\n");
    // Allow 1 write call (first new key), fail on the 2nd write call.
    g_storage->fail_write_after_calls = 1;

    TestHarness h;
    harness_init(&h, MfClassicType1k);

    const uint8_t k1[6] = {0x11, 0x11, 0x11, 0x11, 0x11, 0x11};
    const uint8_t k2[6] = {0x22, 0x22, 0x22, 0x22, 0x22, 0x22};
    const uint8_t k3[6] = {0x33, 0x33, 0x33, 0x33, 0x33, 0x33};

    set_sector_key(&h.nfc_device.mfc_data, 0, false, k1);
    set_sector_key(&h.nfc_device.mfc_data, 0, true, k2);
    set_sector_key(&h.nfc_device.mfc_data, 1, false, k3);

    nfc_scene_key_dict_import_on_enter(&h.app);

    assert(h.notifications.error_count == 1);
    assert(h.notifications.success_count == 0);
    assert(g_dolphin_key_add_count == 0);
    assert(h.scene_manager.prev_scene_calls == 0);
    assert(h.view_dispatcher.switch_count == 1);
    assert(h.view_dispatcher.current_view == NfcViewPopup);
    assert(h.popup.callback != NULL);
    h.popup.callback(h.popup.context);
    SceneManagerEvent ev = {
        .type = SceneManagerEventTypeCustom,
        .event = NfcCustomEventViewExit,
    };
    assert(nfc_scene_key_dict_import_on_event(&h.app, ev));
    assert(h.scene_manager.prev_scene_calls == 1);
    nfc_scene_key_dict_import_on_exit(&h.app);
    assert(g_storage->record_open_count == 0);
    // Stopped immediately on the 2nd key without attempting the 3rd key
    assert(g_storage->write_calls == 2);

    printf("PASS test_import_partial_write_error_mid_batch\n");
}

static void test_import_4k_80_keys_2000_dict_benchmark(void) {
    mock_storage_clear_all(g_storage);

    const size_t dict_keys = 2000;
    size_t dict_size = 0;
    char* dict_content = build_large_dict_content(dict_keys, &dict_size);
    mock_storage_seed(g_storage, NFC_APP_MF_CLASSIC_DICT_USER_PATH, dict_content);
    free(dict_content);

    TestHarness h;
    harness_init(&h, MfClassicType4k);

    uint8_t card_keys[MF_CLASSIC_TOTAL_SECTORS_MAX * 2][MF_CLASSIC_KEY_SIZE];
    for(uint8_t s = 0; s < MF_CLASSIC_TOTAL_SECTORS_MAX; s++) {
        uint8_t* ka = card_keys[s * 2];
        uint8_t* kb = card_keys[s * 2 + 1];
        ka[0] = 0x80;
        ka[1] = 0x0A;
        ka[2] = s;
        ka[3] = (uint8_t)(s ^ 0x55);
        ka[4] = (uint8_t)(s + 0x10);
        ka[5] = (uint8_t)(0xFF - s);

        kb[0] = 0x80;
        kb[1] = 0x0B;
        kb[2] = s;
        kb[3] = (uint8_t)(s ^ 0xAA);
        kb[4] = (uint8_t)(s + 0x20);
        kb[5] = (uint8_t)(0xFE - s);

        set_sector_key(&h.nfc_device.mfc_data, s, false, ka);
        set_sector_key(&h.nfc_device.mfc_data, s, true, kb);
    }

    nfc_scene_key_dict_import_on_enter(&h.app);

    const size_t import_open_calls = g_storage->open_calls;
    const size_t import_bytes_read = g_storage->bytes_read;
    const size_t import_read_calls = g_storage->read_calls;
    const double scans = (double)import_bytes_read / (double)dict_size;

    assert(h.scene_manager.prev_scene_calls == 0);
    assert(h.notifications.error_count == 0);
    assert(h.notifications.success_count == 1);
    assert(g_dolphin_key_add_count == 1);
    assert(strcmp(h.popup.header, "Keys Saved") == 0);
    assert(strcmp(h.popup.text, "80 keys added\nto user dict") == 0);
    assert(import_open_calls == 1);
    // At most 2 full file scans (1 open count scan + 1 filter scan) and <= 52 KiB read
    assert(import_bytes_read <= dict_size * 2 + 64);
    assert(import_bytes_read <= 52 * 1024);

    // Verify all 2,080 keys are present and the 80 new keys appear in first-seen sector order
    KeysDict* dict =
        keys_dict_alloc(NFC_APP_MF_CLASSIC_DICT_USER_PATH, KeysDictModeOpenExisting, 6);
    assert(keys_dict_get_total_keys(dict) == dict_keys + MF_CLASSIC_TOTAL_SECTORS_MAX * 2);
    uint8_t read_key[6];
    assert(keys_dict_rewind(dict));
    for(size_t i = 0; i < dict_keys; i++) {
        assert(keys_dict_get_next_key(dict, read_key, 6));
    }
    for(size_t i = 0; i < MF_CLASSIC_TOTAL_SECTORS_MAX * 2; i++) {
        assert(keys_dict_get_next_key(dict, read_key, 6));
        assert(memcmp(read_key, card_keys[i], MF_CLASSIC_KEY_SIZE) == 0);
    }
    assert(!keys_dict_get_next_key(dict, read_key, 6));
    keys_dict_free(dict);

    nfc_scene_key_dict_import_on_exit(&h.app);
    assert(g_storage->record_open_count == 0);

    printf(
        "BENCH 4K (80 unique keys) vs %zu-key dict (%zu B): opens=%zu reads=%zu bytes_read=%zu (%.2f scans; baseline 81 scans / %zu B)\n",
        dict_keys,
        dict_size,
        import_open_calls,
        import_read_calls,
        import_bytes_read,
        scans,
        dict_size * 81);
}

int main(void) {
    g_storage = mock_storage_alloc();

    test_import_unique_and_deduplicate();
    test_import_single_key_grammar();
    test_import_zero_recovered_keys();
    test_import_storage_write_failure();
    test_import_case_insensitive_hex_matching();
    test_import_all_present_early_exit();
    test_import_partial_write_error_mid_batch();
    test_import_4k_80_keys_2000_dict_benchmark();

    mock_storage_free(g_storage);
    g_storage = NULL;
    return 0;
}
