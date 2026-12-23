#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include <assets_icons.h>
#include <furi.h>
#include <furi_hal.h>
#include <gui/icon_i.h>
#include <lib/momentum/asset_packs_i.h>
#include <lib/momentum/settings.h>
#include <storage/storage.h>
#include <toolbox/compress.h>

/* --------------------------------------------------------------------------
 * Globals required by lib/momentum/asset_packs.c
 * -------------------------------------------------------------------------- */

MomentumSettings momentum_settings;
const IconPath* test_icon_paths = NULL;
size_t test_icon_paths_count = 0;

/* --------------------------------------------------------------------------
 * In-memory mock Storage with strict IPC accounting and 1-to-1 open/close checks
 * -------------------------------------------------------------------------- */

#define MOCK_MAX_NODES 512
#define MOCK_MAX_NAME  128
#define MOCK_MAX_PATH  256
#define MOCK_MAX_DATA  1280

typedef struct {
    char path[MOCK_MAX_PATH];
    char name[MOCK_MAX_NAME];
    int parent;
    bool is_dir;
    uint8_t data[MOCK_MAX_DATA];
    size_t size;
    uint64_t reported_size;
} MockNode;

struct File {
    Storage* storage;
    bool pending_file_close;
    bool pending_dir_close;
    bool is_open;
    int node_idx;
    size_t read_pos;
    int next_child_idx;
};

struct Storage {
    MockNode nodes[MOCK_MAX_NODES];
    int node_count;

    size_t allocated_files;
    size_t open_records;

    /* Synchronous Storage IPC counters */
    size_t stat_calls;
    size_t dir_open_calls;
    size_t dir_open_failed_calls;
    size_t dir_read_calls;
    size_t dir_close_calls;
    size_t file_open_calls;
    size_t file_open_failed_calls;
    size_t file_size_calls;
    size_t file_read_calls;
    size_t file_close_calls;

    bool case_sensitive_lookup;
};

static Storage g_storage;

static size_t mock_total_ipcs(const Storage* s) {
    return s->stat_calls + s->dir_open_calls + s->dir_read_calls + s->dir_close_calls +
           s->file_open_calls + s->file_size_calls + s->file_read_calls + s->file_close_calls;
}

static void mock_reset(void) {
    memset(&g_storage, 0, sizeof(g_storage));
    memset(&momentum_settings, 0, sizeof(momentum_settings));
}

static int mock_find_node(const Storage* s, const char* path) {
    for(int i = 0; i < s->node_count; i++) {
        int cmp = s->case_sensitive_lookup ? strcmp(s->nodes[i].path, path) :
                                             strcasecmp(s->nodes[i].path, path);
        if(cmp == 0) return i;
    }
    return -1;
}

static int mock_add_node(
    Storage* s,
    const char* path,
    bool is_dir,
    const void* data,
    size_t size,
    bool allow_case_dup) {
    if(!allow_case_dup) {
        int existing = mock_find_node(s, path);
        if(existing >= 0) return existing;
    }

    assert(s->node_count < MOCK_MAX_NODES);
    assert(size <= MOCK_MAX_DATA);
    int idx = s->node_count++;
    MockNode* n = &s->nodes[idx];
    snprintf(n->path, sizeof(n->path), "%s", path);
    n->is_dir = is_dir;
    n->size = size;
    if(data && size > 0) memcpy(n->data, data, size);
    n->reported_size = 0;

    const char* slash = strrchr(path, '/');
    if(slash == NULL || slash == path) {
        n->parent = -1;
        snprintf(n->name, sizeof(n->name), "%s", slash ? slash + 1 : path);
    } else {
        char parent_path[MOCK_MAX_PATH];
        size_t plen = (size_t)(slash - path);
        assert(plen < sizeof(parent_path));
        memcpy(parent_path, path, plen);
        parent_path[plen] = '\0';
        n->parent = mock_find_node(s, parent_path);
        assert(n->parent >= 0);
        snprintf(n->name, sizeof(n->name), "%s", slash + 1);
    }
    return idx;
}

static void mock_mkdir_p(Storage* s, const char* path) {
    char buf[MOCK_MAX_PATH];
    snprintf(buf, sizeof(buf), "%s", path);
    for(char* p = buf + 1; *p; p++) {
        if(*p == '/') {
            *p = '\0';
            if(mock_find_node(s, buf) < 0) {
                mock_add_node(s, buf, true, NULL, 0, false);
            }
            *p = '/';
        }
    }
    if(mock_find_node(s, buf) < 0) {
        mock_add_node(s, buf, true, NULL, 0, false);
    }
}

static void mock_set_reported_size(Storage* s, const char* path, uint64_t reported_size) {
    int idx = mock_find_node(s, path);
    assert(idx >= 0);
    s->nodes[idx].reported_size = reported_size;
}

static size_t
    mock_encode_valid_frame(int32_t w, int32_t h, uint8_t tag, uint8_t* out, size_t out_cap) {
    if(w <= 0 || h <= 0 || w > UINT16_MAX || h > UINT16_MAX) {
        assert(out_cap >= 4);
        out[0] = tag;
        out[1] = (uint8_t)(tag + 1);
        out[2] = (uint8_t)(tag + 2);
        out[3] = (uint8_t)(tag + 3);
        return 4;
    }

    size_t bitmap_bytes = (((size_t)w + 7u) / 8u) * (size_t)h;
    if(bitmap_bytes == 0 || bitmap_bytes > COMPRESS_ICON_MAX_DECODED_SIZE) {
        assert(out_cap >= 4);
        out[0] = tag;
        out[1] = (uint8_t)(tag + 1);
        out[2] = (uint8_t)(tag + 2);
        out[3] = (uint8_t)(tag + 3);
        return 4;
    }

    uint8_t raw[COMPRESS_ICON_MAX_DECODED_SIZE];
    memset(raw, tag, bitmap_bytes);

    Compress* comp = compress_alloc(CompressTypeHeatshrink, &compress_config_heatshrink_default);
    assert(comp != NULL);
    size_t encoded_size = 0;
    bool ok = compress_encode(comp, raw, bitmap_bytes, out, out_cap, &encoded_size);
    compress_free(comp);
    assert(ok && encoded_size > 0);
    return encoded_size;
}

static void mock_add_bmx(Storage* s, const char* path, int32_t w, int32_t h, uint8_t tag) {
    uint8_t payload[8 + COMPRESS_ICON_MAX_DECODED_SIZE + 64];
    memcpy(payload, &w, sizeof(w));
    memcpy(payload + 4, &h, sizeof(h));
    size_t frame_size = mock_encode_valid_frame(w, h, tag, payload + 8, sizeof(payload) - 8);
    assert(8 + frame_size <= MOCK_MAX_DATA);
    mock_add_node(s, path, false, payload, 8 + frame_size, false);
}

static void mock_add_font(
    Storage* s,
    const char* path,
    uint8_t leading,
    int8_t ascent,
    int8_t descent,
    bool allow_case_dup) {
    uint8_t buf[32];
    memset(buf, 0x5A, sizeof(buf));
    buf[10] = leading;
    buf[15] = (uint8_t)ascent;
    buf[16] = (uint8_t)descent;
    mock_add_node(s, path, false, buf, sizeof(buf), allow_case_dup);
}

static void mock_add_animated_icon(
    Storage* s,
    const char* dir_path,
    int32_t w,
    int32_t h,
    int32_t fps,
    int32_t frame_count,
    int32_t actual_frames) {
    mock_mkdir_p(s, dir_path);
    struct {
        int32_t width;
        int32_t height;
        int32_t frame_rate;
        int32_t frame_count;
    } __attribute__((packed)) meta = {
        .width = w,
        .height = h,
        .frame_rate = fps,
        .frame_count = frame_count,
    };

    char p[MOCK_MAX_PATH];
    snprintf(p, sizeof(p), "%s/meta", dir_path);
    mock_add_node(s, p, false, &meta, sizeof(meta), false);

    for(int32_t i = 0; i < actual_frames; i++) {
        uint8_t frame_bytes[COMPRESS_ICON_MAX_DECODED_SIZE + 64];
        size_t frame_size =
            mock_encode_valid_frame(w, h, (uint8_t)(0xA0 + i), frame_bytes, sizeof(frame_bytes));
        assert(frame_size <= MOCK_MAX_DATA);
        snprintf(p, sizeof(p), "%s/frame_%02d.bm", dir_path, i);
        mock_add_node(s, p, false, frame_bytes, frame_size, false);
    }
}

void* furi_record_open(const char* name) {
    assert(strcmp(name, RECORD_STORAGE) == 0);
    g_storage.open_records++;
    return &g_storage;
}

void furi_record_close(const char* name) {
    assert(strcmp(name, RECORD_STORAGE) == 0);
    assert(g_storage.open_records > 0);
    g_storage.open_records--;
}

File* storage_file_alloc(Storage* storage) {
    File* f = calloc(1, sizeof(File));
    assert(f != NULL);
    f->storage = storage;
    f->node_idx = -1;
    storage->allocated_files++;
    return f;
}

void storage_file_free(File* file) {
    assert(file != NULL);
    assert(!file->pending_file_close);
    assert(!file->pending_dir_close);
    assert(file->storage->allocated_files > 0);
    file->storage->allocated_files--;
    free(file);
}

FS_Error storage_common_stat(Storage* storage, const char* path, FileInfo* fileinfo) {
    storage->stat_calls++;
    int idx = mock_find_node(storage, path);
    if(idx < 0) return FSE_NOT_EXIST;
    if(fileinfo) {
        fileinfo->flags = storage->nodes[idx].is_dir ? FSF_DIRECTORY : 0;
        fileinfo->size = storage->nodes[idx].size;
    }
    return FSE_OK;
}

bool storage_file_open(
    File* file,
    const char* path,
    FS_AccessMode access_mode,
    FS_OpenMode open_mode) {
    assert(access_mode == FSAM_READ);
    assert(open_mode == FSOM_OPEN_EXISTING);
    assert(!file->pending_file_close);
    assert(!file->pending_dir_close);

    file->storage->file_open_calls++;
    file->pending_file_close = true;
    file->read_pos = 0;

    int idx = mock_find_node(file->storage, path);
    if(idx < 0 || file->storage->nodes[idx].is_dir) {
        file->storage->file_open_failed_calls++;
        file->is_open = false;
        file->node_idx = -1;
        return false;
    }
    file->is_open = true;
    file->node_idx = idx;
    return true;
}

bool storage_file_close(File* file) {
    /* Strict 1-to-1 check: catches any redundant storage_file_close() */
    assert(file->pending_file_close);
    file->storage->file_close_calls++;
    file->pending_file_close = false;
    file->is_open = false;
    file->node_idx = -1;
    file->read_pos = 0;
    return true;
}

uint64_t storage_file_size(File* file) {
    assert(file->is_open && file->node_idx >= 0);
    file->storage->file_size_calls++;
    const MockNode* n = &file->storage->nodes[file->node_idx];
    return n->reported_size ? n->reported_size : n->size;
}

size_t storage_file_read(File* file, void* buff, size_t bytes_to_read) {
    assert(file->is_open && file->node_idx >= 0);
    file->storage->file_read_calls++;
    const MockNode* n = &file->storage->nodes[file->node_idx];
    if(file->read_pos >= n->size) return 0;
    size_t avail = n->size - file->read_pos;
    size_t nread = bytes_to_read < avail ? bytes_to_read : avail;
    memcpy(buff, n->data + file->read_pos, nread);
    file->read_pos += nread;
    return nread;
}

bool storage_dir_open(File* file, const char* path) {
    assert(!file->pending_file_close);
    assert(!file->pending_dir_close);

    file->storage->dir_open_calls++;
    file->pending_dir_close = true;
    file->next_child_idx = 0;

    int idx = mock_find_node(file->storage, path);
    if(idx < 0 || !file->storage->nodes[idx].is_dir) {
        file->storage->dir_open_failed_calls++;
        file->is_open = false;
        file->node_idx = -1;
        return false;
    }
    file->is_open = true;
    file->node_idx = idx;
    return true;
}

bool storage_dir_close(File* file) {
    /* Strict 1-to-1 check: storage.h requires close even after failed dir_open */
    assert(file->pending_dir_close);
    file->storage->dir_close_calls++;
    file->pending_dir_close = false;
    file->is_open = false;
    file->node_idx = -1;
    file->next_child_idx = 0;
    return true;
}

bool storage_dir_read(File* file, FileInfo* fileinfo, char* name, uint16_t name_length) {
    assert(file->is_open && file->node_idx >= 0);
    file->storage->dir_read_calls++;
    Storage* s = file->storage;
    while(file->next_child_idx < s->node_count) {
        int i = file->next_child_idx++;
        if(s->nodes[i].parent == file->node_idx) {
            if(fileinfo) {
                fileinfo->flags = s->nodes[i].is_dir ? FSF_DIRECTORY : 0;
                fileinfo->size = s->nodes[i].size;
            }
            if(name && name_length > 0) {
                snprintf(name, name_length, "%s", s->nodes[i].name);
            }
            return true;
        }
    }
    return false;
}

/* --------------------------------------------------------------------------
 * Synthetic Icon definitions matching firmware ICON_PATHS structure
 * -------------------------------------------------------------------------- */

static const uint8_t dummy_frame_0[] = {0x00};
static const uint8_t* const dummy_static_frames[] = {dummy_frame_0};
static const uint8_t* const dummy_anim_frames[] = {dummy_frame_0, dummy_frame_0, dummy_frame_0};

#define DEFINE_STATIC_ICON(sym)        \
    static const Icon sym = {          \
        .width = 10,                   \
        .height = 10,                  \
        .frame_count = 1,              \
        .frame_rate = 0,               \
        .frames = dummy_static_frames, \
    }

#define DEFINE_ANIM_ICON(sym)        \
    static const Icon sym = {        \
        .width = 14,                 \
        .height = 14,                \
        .frame_count = 3,            \
        .frame_rate = 6,             \
        .frames = dummy_anim_frames, \
    }

/* WatchDogs 10 static icons */
DEFINE_STATIC_ICON(I_DolphinSuccess_91x55);
DEFINE_STATIC_ICON(I_NFC_dolphin_emulation_51x64);
DEFINE_STATIC_ICON(I_passport_128x64);
DEFINE_STATIC_ICON(I_passport_bad_46x49);
DEFINE_STATIC_ICON(I_passport_happy_46x49);
DEFINE_STATIC_ICON(I_passport_okay_46x49);
DEFINE_STATIC_ICON(I_RFIDDolphinReceive_97x61);
DEFINE_STATIC_ICON(I_RFIDDolphinSend_97x61);
DEFINE_STATIC_ICON(I_Fishing_123x52);
DEFINE_STATIC_ICON(I_Scanning_123x52);

/* Depth-2, depth-3, animated, and extra icons */
DEFINE_STATIC_ICON(I_Ble_connected_15x15);
DEFINE_STATIC_ICON(I_Ble_disconnected_15x15);
DEFINE_STATIC_ICON(I_Deep3_8x8);
DEFINE_STATIC_ICON(I_TooDeep4_8x8);
DEFINE_ANIM_ICON(A_NFC_14);
DEFINE_ANIM_ICON(A_Loading_24);

/* Filler icons to simulate a realistic 171-entry ICON_PATHS table */
#define FULL_ICON_TABLE_SIZE 171
static Icon g_filler_icons[FULL_ICON_TABLE_SIZE];
static char g_filler_paths[FULL_ICON_TABLE_SIZE][64];
static IconPath g_full_icon_paths[FULL_ICON_TABLE_SIZE];

static int icon_path_cmp(const void* a, const void* b) {
    return strcasecmp(((const IconPath*)a)->path, ((const IconPath*)b)->path);
}

static void init_full_icon_paths(void) {
    const IconPath known[] = {
        {&I_DolphinSuccess_91x55, "Dolphin/DolphinSuccess_91x55"},
        {&I_NFC_dolphin_emulation_51x64, "NFC/NFC_dolphin_emulation_51x64"},
        {&I_passport_128x64, "Passport/passport_128x64"},
        {&I_passport_bad_46x49, "Passport/passport_bad_46x49"},
        {&I_passport_happy_46x49, "Passport/passport_happy_46x49"},
        {&I_passport_okay_46x49, "Passport/passport_okay_46x49"},
        {&I_RFIDDolphinReceive_97x61, "RFID/RFIDDolphinReceive_97x61"},
        {&I_RFIDDolphinSend_97x61, "RFID/RFIDDolphinSend_97x61"},
        {&I_Fishing_123x52, "SubGhz/Fishing_123x52"},
        {&I_Scanning_123x52, "SubGhz/Scanning_123x52"},
        {&I_Ble_connected_15x15, "BLE/BLE_HID/Ble_connected_15x15"},
        {&I_Ble_disconnected_15x15, "BLE/BLE_HID/Ble_disconnected_15x15"},
        {&I_Deep3_8x8, "L1/L2/L3/Deep3_8x8"},
        {&I_TooDeep4_8x8, "L1/L2/L3/L4/TooDeep4_8x8"},
        {&A_NFC_14, "MainMenu/NFC_14"},
        {&A_Loading_24, "Common/Loading_24"},
    };
    const size_t n_known = sizeof(known) / sizeof(known[0]);
    for(size_t i = 0; i < n_known; i++) {
        g_full_icon_paths[i] = known[i];
    }
    for(size_t i = n_known; i < FULL_ICON_TABLE_SIZE; i++) {
        Icon tmp = {
            .width = 8,
            .height = 8,
            .frame_count = 1,
            .frame_rate = 0,
            .frames = dummy_static_frames,
        };
        memcpy(&g_filler_icons[i], &tmp, sizeof(Icon));
        snprintf(g_filler_paths[i], sizeof(g_filler_paths[i]), "Cat%02zu/Icon_%03zu", i % 18, i);
        g_full_icon_paths[i].icon = &g_filler_icons[i];
        g_full_icon_paths[i].path = g_filler_paths[i];
    }
    qsort(g_full_icon_paths, FULL_ICON_TABLE_SIZE, sizeof(IconPath), icon_path_cmp);
    test_icon_paths = g_full_icon_paths;
    test_icon_paths_count = FULL_ICON_TABLE_SIZE;
}

static void assert_storage_clean(void) {
    assert(g_storage.allocated_files == 0);
    assert(g_storage.open_records == 0);
    assert(g_storage.file_open_calls == g_storage.file_close_calls);
    assert(g_storage.dir_open_calls == g_storage.dir_close_calls);
}

/* --------------------------------------------------------------------------
 * Test cases
 * -------------------------------------------------------------------------- */

static void test_empty_pack(void) {
    /* Case 1a: Pack exists with neither Icons/ nor Fonts/ */
    mock_reset();
    init_full_icon_paths();
    snprintf(momentum_settings.asset_pack, ASSET_PACKS_NAME_LEN, "EmptyPack");
    mock_mkdir_p(&g_storage, "/ext/asset_packs/EmptyPack");

    asset_packs_init();
    assert(asset_packs != NULL);
    assert_storage_clean();
    assert(g_storage.file_open_failed_calls == 0);
    assert(g_storage.file_open_calls == 0);
    assert(mock_total_ipcs(&g_storage) <= 7);
    printf(
        "  [PASS] empty pack (no subdirs): %zu total IPCs, %zu failed file opens\n",
        mock_total_ipcs(&g_storage),
        g_storage.file_open_failed_calls);
    asset_packs_free();

    /* Case 1b: Pack exists with empty Icons/ and empty Fonts/ */
    mock_reset();
    init_full_icon_paths();
    snprintf(momentum_settings.asset_pack, ASSET_PACKS_NAME_LEN, "EmptyPack");
    mock_mkdir_p(&g_storage, "/ext/asset_packs/EmptyPack/Icons");
    mock_mkdir_p(&g_storage, "/ext/asset_packs/EmptyPack/Fonts");

    asset_packs_init();
    assert(asset_packs != NULL);
    assert_storage_clean();
    assert(g_storage.file_open_failed_calls == 0);
    assert(g_storage.file_open_calls == 0);
    assert(mock_total_ipcs(&g_storage) <= 7);
    printf(
        "  [PASS] empty pack (empty Icons+Fonts): %zu total IPCs (baseline: 355), %zu failed file opens\n",
        mock_total_ipcs(&g_storage),
        g_storage.file_open_failed_calls);
    asset_packs_free();
}

static void test_watchdogs_equivalent_pack(void) {
    mock_reset();
    init_full_icon_paths();
    snprintf(momentum_settings.asset_pack, ASSET_PACKS_NAME_LEN, "WatchDogs");

    mock_mkdir_p(&g_storage, "/ext/asset_packs/WatchDogs/Icons/Dolphin");
    mock_mkdir_p(&g_storage, "/ext/asset_packs/WatchDogs/Icons/NFC");
    mock_mkdir_p(&g_storage, "/ext/asset_packs/WatchDogs/Icons/Passport");
    mock_mkdir_p(&g_storage, "/ext/asset_packs/WatchDogs/Icons/RFID");
    mock_mkdir_p(&g_storage, "/ext/asset_packs/WatchDogs/Icons/SubGhz");
    mock_mkdir_p(&g_storage, "/ext/asset_packs/WatchDogs/Fonts");

    mock_add_bmx(
        &g_storage, "/ext/asset_packs/WatchDogs/Icons/Dolphin/DolphinSuccess_91x55.bmx", 91, 55, 1);
    mock_add_bmx(
        &g_storage,
        "/ext/asset_packs/WatchDogs/Icons/NFC/NFC_dolphin_emulation_51x64.bmx",
        51,
        64,
        2);
    mock_add_bmx(
        &g_storage, "/ext/asset_packs/WatchDogs/Icons/Passport/passport_128x64.bmx", 128, 64, 3);
    mock_add_bmx(
        &g_storage, "/ext/asset_packs/WatchDogs/Icons/Passport/passport_bad_46x49.bmx", 46, 49, 4);
    mock_add_bmx(
        &g_storage,
        "/ext/asset_packs/WatchDogs/Icons/Passport/passport_happy_46x49.bmx",
        46,
        49,
        5);
    mock_add_bmx(
        &g_storage, "/ext/asset_packs/WatchDogs/Icons/Passport/passport_okay_46x49.bmx", 46, 49, 6);
    mock_add_bmx(
        &g_storage,
        "/ext/asset_packs/WatchDogs/Icons/RFID/RFIDDolphinReceive_97x61.bmx",
        97,
        61,
        7);
    mock_add_bmx(
        &g_storage, "/ext/asset_packs/WatchDogs/Icons/RFID/RFIDDolphinSend_97x61.bmx", 97, 61, 8);
    mock_add_bmx(
        &g_storage, "/ext/asset_packs/WatchDogs/Icons/SubGhz/Fishing_123x52.bmx", 123, 52, 9);
    mock_add_bmx(
        &g_storage, "/ext/asset_packs/WatchDogs/Icons/SubGhz/Scanning_123x52.bmx", 123, 52, 10);

    mock_add_font(&g_storage, "/ext/asset_packs/WatchDogs/Fonts/Primary.u8f", 10, 8, 2, false);
    mock_add_font(&g_storage, "/ext/asset_packs/WatchDogs/Fonts/Secondary.u8f", 9, 7, 1, false);
    mock_add_font(&g_storage, "/ext/asset_packs/WatchDogs/Fonts/Keyboard.u8f", 11, 9, 2, false);

    asset_packs_init();
    assert(asset_packs != NULL);
    assert_storage_clean();

    /* All 10 icons swapped */
    const Icon* expected_icons[] = {
        &I_DolphinSuccess_91x55,
        &I_NFC_dolphin_emulation_51x64,
        &I_passport_128x64,
        &I_passport_bad_46x49,
        &I_passport_happy_46x49,
        &I_passport_okay_46x49,
        &I_RFIDDolphinReceive_97x61,
        &I_RFIDDolphinSend_97x61,
        &I_Fishing_123x52,
        &I_Scanning_123x52,
    };
    for(size_t i = 0; i < sizeof(expected_icons) / sizeof(expected_icons[0]); i++) {
        const Icon* swapped = asset_packs_swap_icon(expected_icons[i]);
        assert(swapped != expected_icons[i]);
        assert(swapped->frame_count == 1);
    }
    assert(asset_packs_swap_icon(&I_Ble_connected_15x15) == &I_Ble_connected_15x15);
    assert(asset_packs_swap_icon(&I_DolphinSuccess_91x55)->width == 91);
    assert(asset_packs_swap_icon(&I_DolphinSuccess_91x55)->height == 55);

    /* Exactly 3 fonts loaded */
    assert(asset_packs->fonts[FontPrimary] != NULL);
    assert(asset_packs->fonts[FontSecondary] != NULL);
    assert(asset_packs->fonts[FontKeyboard] != NULL);
    assert(asset_packs->fonts[FontBigNumbers] == NULL);
    assert(asset_packs->fonts[FontBatteryPercent] == NULL);
    assert(asset_packs->font_params[FontPrimary]->leading_default == 10);
    assert(asset_packs->font_params[FontPrimary]->height == 8);
    assert(asset_packs->font_params[FontPrimary]->descender == 2);

    assert(g_storage.file_open_failed_calls == 0);
    assert(mock_total_ipcs(&g_storage) == 102);
    printf(
        "  [PASS] WatchDogs-equivalent pack: 10 icons + 3 fonts, %zu total IPCs (baseline: 391), %zu failed file opens\n",
        mock_total_ipcs(&g_storage),
        g_storage.file_open_failed_calls);

    asset_packs_free();
}

static void test_depth2_and_depth_limit(void) {
    mock_reset();
    init_full_icon_paths();
    snprintf(momentum_settings.asset_pack, ASSET_PACKS_NAME_LEN, "DepthPack");

    mock_mkdir_p(&g_storage, "/ext/asset_packs/DepthPack/Icons/BLE/BLE_HID");
    mock_add_bmx(
        &g_storage,
        "/ext/asset_packs/DepthPack/Icons/BLE/BLE_HID/Ble_connected_15x15.bmx",
        15,
        15,
        0x20);
    mock_add_bmx(
        &g_storage,
        "/ext/asset_packs/DepthPack/Icons/BLE/BLE_HID/Ble_disconnected_15x15.bmx",
        15,
        15,
        0x21);

    mock_mkdir_p(&g_storage, "/ext/asset_packs/DepthPack/Icons/L1/L2/L3/L4");
    mock_add_bmx(
        &g_storage, "/ext/asset_packs/DepthPack/Icons/L1/L2/L3/Deep3_8x8.bmx", 8, 8, 0x30);
    mock_add_bmx(
        &g_storage, "/ext/asset_packs/DepthPack/Icons/L1/L2/L3/L4/TooDeep4_8x8.bmx", 8, 8, 0x40);

    asset_packs_init();
    assert(asset_packs != NULL);
    assert_storage_clean();
    assert(g_storage.file_open_failed_calls == 0);

    assert(asset_packs_swap_icon(&I_Ble_connected_15x15) != &I_Ble_connected_15x15);
    assert(asset_packs_swap_icon(&I_Ble_disconnected_15x15) != &I_Ble_disconnected_15x15);
    assert(asset_packs_swap_icon(&I_Deep3_8x8) != &I_Deep3_8x8);
    /* Depth 4 is beyond max depth 3, so it is not traversed */
    assert(asset_packs_swap_icon(&I_TooDeep4_8x8) == &I_TooDeep4_8x8);

    printf("  [PASS] depth-2 BLE/BLE_HID + depth-3 bound enforced\n");
    asset_packs_free();
}

static void test_animated_icons_and_close_pairing(void) {
    /* Valid animated icon + missing meta + missing frame */
    mock_reset();
    init_full_icon_paths();
    snprintf(momentum_settings.asset_pack, ASSET_PACKS_NAME_LEN, "AnimPack");

    mock_add_animated_icon(
        &g_storage, "/ext/asset_packs/AnimPack/Icons/MainMenu/NFC_14", 14, 14, 6, 3, 3);
    /* Animated icon dir missing meta file */
    mock_mkdir_p(&g_storage, "/ext/asset_packs/AnimPack/Icons/Common/Loading_24");

    asset_packs_init();
    assert(asset_packs != NULL);
    assert_storage_clean();

    const Icon* swapped = asset_packs_swap_icon(&A_NFC_14);
    assert(swapped != &A_NFC_14);
    assert(swapped->width == 14);
    assert(swapped->height == 14);
    assert(swapped->frame_count == 3);
    assert(swapped->frame_rate == 6);
    CompressIcon* dec = compress_icon_alloc(COMPRESS_ICON_MAX_DECODED_SIZE);
    uint8_t* decoded = NULL;
    compress_icon_decode(dec, swapped->frames[0], &decoded);
    assert(decoded != NULL && decoded[0] == 0xA0);
    compress_icon_decode(dec, swapped->frames[2], &decoded);
    assert(decoded != NULL && decoded[0] == 0xA2);
    compress_icon_free(dec);

    /* Loading_24 lacked meta, so not swapped, and its 1 failed open paired with 1 close */
    assert(asset_packs_swap_icon(&A_Loading_24) == &A_Loading_24);
    assert(g_storage.file_open_failed_calls == 1);
    /* NFC_14: 1 meta + 3 frames = 4 opens; Loading_24: 1 failed meta open => 5 opens, 5 closes */
    assert(g_storage.file_open_calls == 5);
    assert(g_storage.file_close_calls == 5);
    /* Only Icons, MainMenu, Common, Fonts opened as dirs (never NFC_14 or Loading_24) */
    assert(g_storage.dir_open_calls == 4);

    asset_packs_free();

    /* Animated icon with truncated frame list (missing frame_02.bm) */
    mock_reset();
    init_full_icon_paths();
    snprintf(momentum_settings.asset_pack, ASSET_PACKS_NAME_LEN, "AnimBroken");
    mock_add_animated_icon(
        &g_storage, "/ext/asset_packs/AnimBroken/Icons/MainMenu/NFC_14", 14, 14, 6, 3, 2);

    asset_packs_init();
    assert(asset_packs != NULL);
    assert_storage_clean();
    assert(asset_packs_swap_icon(&A_NFC_14) == &A_NFC_14);
    /* 1 meta + frame_00 + frame_01 + failed frame_02 = 4 opens, 4 closes */
    assert(g_storage.file_open_calls == 4);
    assert(g_storage.file_close_calls == 4);
    assert(g_storage.file_open_failed_calls == 1);

    printf(
        "  [PASS] animated icons: 1-to-1 open/close on success, missing meta, and missing frame\n");
    asset_packs_free();
}

static void test_case_insensitive_and_duplicates(void) {
    mock_reset();
    init_full_icon_paths();
    g_storage.case_sensitive_lookup = true;
    snprintf(momentum_settings.asset_pack, ASSET_PACKS_NAME_LEN, "CasePack");

    mock_mkdir_p(&g_storage, "/ext/asset_packs/CasePack/Icons/dolphin");
    mock_add_bmx(
        &g_storage,
        "/ext/asset_packs/CasePack/Icons/dolphin/dolphinsuccess_91x55.BMX",
        91,
        55,
        0x55);
    mock_add_animated_icon(
        &g_storage, "/ext/asset_packs/CasePack/Icons/mainmenu/nfc_14", 14, 14, 5, 2, 2);
    mock_mkdir_p(&g_storage, "/ext/asset_packs/CasePack/Fonts");
    mock_add_font(&g_storage, "/ext/asset_packs/CasePack/Fonts/PRIMARY.U8F", 12, 9, 3, true);
    mock_add_font(&g_storage, "/ext/asset_packs/CasePack/Fonts/primary.u8f", 99, 9, 3, true);

    asset_packs_init();
    assert(asset_packs != NULL);
    assert_storage_clean();
    assert(g_storage.file_open_failed_calls == 0);

    assert(asset_packs_swap_icon(&I_DolphinSuccess_91x55) != &I_DolphinSuccess_91x55);
    assert(asset_packs_swap_icon(&A_NFC_14) != &A_NFC_14);
    assert(asset_packs->fonts[FontPrimary] != NULL);
    /* First matching font wins; duplicate slot skipped without opening */
    assert(asset_packs->font_params[FontPrimary]->leading_default == 12);
    /* 1 static icon + (1 meta + 2 frames) + 1 font = 5 opens */
    assert(g_storage.file_open_calls == 5);

    printf("  [PASS] case-insensitive matching and duplicate font slot skipping\n");
    asset_packs_free();
}

static void test_dotfiles_unknown_and_prefix_trap(void) {
    mock_reset();
    init_full_icon_paths();
    snprintf(momentum_settings.asset_pack, ASSET_PACKS_NAME_LEN, "NoisePack");

    mock_mkdir_p(&g_storage, "/ext/asset_packs/NoisePack/Icons/Sub");
    mock_add_bmx(&g_storage, "/ext/asset_packs/NoisePack/Icons/Sub/Fishing_123x52.bmx", 10, 10, 1);
    mock_mkdir_p(&g_storage, "/ext/asset_packs/NoisePack/Icons/Unrelated/Deep");
    mock_add_bmx(&g_storage, "/ext/asset_packs/NoisePack/Icons/.DS_Store", 1, 1, 0);
    mock_add_bmx(&g_storage, "/ext/asset_packs/NoisePack/Icons/._Dolphin.bmx", 1, 1, 0);
    mock_add_bmx(&g_storage, "/ext/asset_packs/NoisePack/Icons/.bmx", 1, 1, 0);
    mock_add_bmx(&g_storage, "/ext/asset_packs/NoisePack/Icons/README.txt", 1, 1, 0);
    mock_add_bmx(&g_storage, "/ext/asset_packs/NoisePack/Icons/Unknown.bmx", 1, 1, 0);

    mock_mkdir_p(&g_storage, "/ext/asset_packs/NoisePack/Fonts/Primary.u8f");
    mock_add_font(&g_storage, "/ext/asset_packs/NoisePack/Fonts/.DS_Store", 10, 8, 2, false);
    mock_add_font(&g_storage, "/ext/asset_packs/NoisePack/Fonts/._Primary.u8f", 10, 8, 2, false);
    mock_add_font(&g_storage, "/ext/asset_packs/NoisePack/Fonts/.u8f", 10, 8, 2, false);
    mock_add_font(&g_storage, "/ext/asset_packs/NoisePack/Fonts/Unknown.u8f", 10, 8, 2, false);
    mock_add_font(&g_storage, "/ext/asset_packs/NoisePack/Fonts/Primary.txt", 10, 8, 2, false);

    asset_packs_init();
    assert(asset_packs != NULL);
    assert_storage_clean();
    assert(g_storage.file_open_calls == 0);
    assert(g_storage.file_open_failed_calls == 0);
    /* Only Icons/ and Fonts/ opened; Sub/ and Unrelated/ pruned without dir_open */
    assert(g_storage.dir_open_calls == 2);
    assert(asset_packs->fonts[FontPrimary] == NULL);

    printf("  [PASS] dotfiles, unknown entries, and prefix-trap directory pruned\n");
    asset_packs_free();
}

static void test_empty_icon_paths_ram_exec(void) {
    mock_reset();
    test_icon_paths = NULL;
    test_icon_paths_count = 0;
    snprintf(momentum_settings.asset_pack, ASSET_PACKS_NAME_LEN, "RamExecPack");

    mock_mkdir_p(&g_storage, "/ext/asset_packs/RamExecPack/Icons/Dolphin");
    mock_add_bmx(
        &g_storage,
        "/ext/asset_packs/RamExecPack/Icons/Dolphin/DolphinSuccess_91x55.bmx",
        91,
        55,
        1);
    mock_mkdir_p(&g_storage, "/ext/asset_packs/RamExecPack/Fonts");
    mock_add_font(&g_storage, "/ext/asset_packs/RamExecPack/Fonts/Secondary.u8f", 9, 7, 1, false);

    asset_packs_init();
    assert(asset_packs != NULL);
    assert_storage_clean();
    /* Icons/ skipped entirely when ICON_PATHS_COUNT == 0; only Fonts/ opened */
    assert(g_storage.dir_open_calls == 1);
    assert(g_storage.file_open_failed_calls == 0);
    assert(asset_packs->fonts[FontSecondary] != NULL);

    printf("  [PASS] FURI_RAM_EXEC empty ICON_PATHS skips Icons/ and loads Fonts/\n");
    asset_packs_free();
}

static void test_missing_directories(void) {
    /* Missing pack directory */
    mock_reset();
    init_full_icon_paths();
    snprintf(momentum_settings.asset_pack, ASSET_PACKS_NAME_LEN, "NoSuchPack");

    asset_packs_init();
    assert(asset_packs == NULL);
    assert_storage_clean();
    assert(g_storage.stat_calls == 1);
    assert(g_storage.dir_open_calls == 0);
    assert(g_storage.file_open_calls == 0);

    /* Pack with only Icons/ (Fonts/ missing) */
    mock_reset();
    init_full_icon_paths();
    snprintf(momentum_settings.asset_pack, ASSET_PACKS_NAME_LEN, "IconsOnly");
    mock_mkdir_p(&g_storage, "/ext/asset_packs/IconsOnly/Icons/Dolphin");
    mock_add_bmx(
        &g_storage, "/ext/asset_packs/IconsOnly/Icons/Dolphin/DolphinSuccess_91x55.bmx", 91, 55, 1);

    asset_packs_init();
    assert(asset_packs != NULL);
    assert_storage_clean();
    assert(g_storage.dir_open_failed_calls == 1);
    assert(g_storage.file_open_failed_calls == 0);
    assert(asset_packs_swap_icon(&I_DolphinSuccess_91x55) != &I_DolphinSuccess_91x55);
    assert(asset_packs->fonts[FontPrimary] == NULL);
    asset_packs_free();

    /* Pack with only Fonts/ (Icons/ missing) */
    mock_reset();
    init_full_icon_paths();
    snprintf(momentum_settings.asset_pack, ASSET_PACKS_NAME_LEN, "FontsOnly");
    mock_mkdir_p(&g_storage, "/ext/asset_packs/FontsOnly/Fonts");
    mock_add_font(&g_storage, "/ext/asset_packs/FontsOnly/Fonts/BigNumbers.u8f", 14, 12, 0, false);

    asset_packs_init();
    assert(asset_packs != NULL);
    assert_storage_clean();
    assert(g_storage.dir_open_failed_calls == 1);
    assert(g_storage.file_open_failed_calls == 0);
    assert(asset_packs->fonts[FontBigNumbers] != NULL);
    assert(asset_packs_swap_icon(&I_DolphinSuccess_91x55) == &I_DolphinSuccess_91x55);
    asset_packs_free();

    printf(
        "  [PASS] missing pack, missing Fonts/, and missing Icons/ directories handled cleanly\n");
}

static void test_animated_icon_meta_bounds(void) {
    const struct {
        int32_t w;
        int32_t h;
        int32_t fps;
        int32_t frame_count;
    } invalid_cases[] = {
        {14, 14, 6, 0x40000000}, /* 32-bit multiplication overflow */
        {14, 14, 6, UINT8_MAX + 1}, /* exceeds Icon.frame_count (uint8_t) */
        {14, 14, 6, 0}, /* zero frames */
        {14, 14, 6, -1}, /* negative frames */
        {0, 14, 6, 2}, /* zero width */
        {-1, 14, 6, 2}, /* negative width */
        {UINT16_MAX + 1, 14, 6, 2}, /* width exceeds uint16_t */
        {14, 0, 6, 2}, /* zero height */
        {14, -1, 6, 2}, /* negative height */
        {14, UINT16_MAX + 1, 6, 2}, /* height exceeds uint16_t */
        {14, 14, -1, 2}, /* negative frame_rate */
        {14, 14, UINT8_MAX + 1, 2}, /* frame_rate exceeds uint8_t */
    };

    for(size_t c = 0; c < sizeof(invalid_cases) / sizeof(invalid_cases[0]); c++) {
        mock_reset();
        init_full_icon_paths();
        snprintf(momentum_settings.asset_pack, ASSET_PACKS_NAME_LEN, "BadAnimMeta");
        mock_add_animated_icon(
            &g_storage,
            "/ext/asset_packs/BadAnimMeta/Icons/MainMenu/NFC_14",
            invalid_cases[c].w,
            invalid_cases[c].h,
            invalid_cases[c].fps,
            invalid_cases[c].frame_count,
            0);

        asset_packs_init();
        assert(asset_packs != NULL);
        assert_storage_clean();
        assert(asset_packs_swap_icon(&A_NFC_14) == &A_NFC_14);
        /* Only /meta should have been opened; no frame files attempted */
        assert(g_storage.file_open_calls == 1);
        assert(g_storage.file_close_calls == 1);
        asset_packs_free();
    }

    /* Boundary valid case: frame_count = 255 (UINT8_MAX) with frame_00.bm..frame_254.bm */
    mock_reset();
    init_full_icon_paths();
    snprintf(momentum_settings.asset_pack, ASSET_PACKS_NAME_LEN, "MaxAnimPack");
    mock_add_animated_icon(
        &g_storage,
        "/ext/asset_packs/MaxAnimPack/Icons/MainMenu/NFC_14",
        128,
        64,
        UINT8_MAX,
        UINT8_MAX,
        UINT8_MAX);

    asset_packs_init();
    assert(asset_packs != NULL);
    assert_storage_clean();
    const Icon* swapped = asset_packs_swap_icon(&A_NFC_14);
    assert(swapped != &A_NFC_14);
    assert(swapped->width == 128);
    assert(swapped->height == 64);
    assert(swapped->frame_rate == UINT8_MAX);
    assert(swapped->frame_count == UINT8_MAX);
    CompressIcon* dec = compress_icon_alloc(COMPRESS_ICON_MAX_DECODED_SIZE);
    uint8_t* decoded = NULL;
    compress_icon_decode(dec, swapped->frames[0], &decoded);
    assert(decoded != NULL && decoded[0] == 0xA0);
    compress_icon_decode(dec, swapped->frames[254], &decoded);
    assert(decoded != NULL && decoded[0] == (uint8_t)(0xA0 + 254));
    compress_icon_free(dec);
    asset_packs_free();

    /* Oversized decoded bitmap dimensions (UINT16_MAX x UINT16_MAX) rejected by frame validator */
    mock_reset();
    init_full_icon_paths();
    snprintf(momentum_settings.asset_pack, ASSET_PACKS_NAME_LEN, "HugeAnimDims");
    mock_add_animated_icon(
        &g_storage,
        "/ext/asset_packs/HugeAnimDims/Icons/MainMenu/NFC_14",
        UINT16_MAX,
        UINT16_MAX,
        6,
        2,
        2);

    asset_packs_init();
    assert(asset_packs != NULL);
    assert_storage_clean();
    assert(asset_packs_swap_icon(&A_NFC_14) == &A_NFC_14);
    asset_packs_free();

    printf("  [PASS] animated icon metadata bounds (including 0x40000000, 256, and valid 255)\n");
}

static void test_animated_icon_frame_size_bounds(void) {
    /* Mid-sequence oversized frame must free prior frames without leaking */
    mock_reset();
    init_full_icon_paths();
    snprintf(momentum_settings.asset_pack, ASSET_PACKS_NAME_LEN, "BigFramePack");
    mock_add_animated_icon(
        &g_storage, "/ext/asset_packs/BigFramePack/Icons/MainMenu/NFC_14", 14, 14, 6, 3, 3);
    mock_set_reported_size(
        &g_storage,
        "/ext/asset_packs/BigFramePack/Icons/MainMenu/NFC_14/frame_01.bm",
        ASSET_PACKS_MAX_FRAME_SIZE + 1);

    asset_packs_init();
    assert(asset_packs != NULL);
    assert_storage_clean();
    assert(asset_packs_swap_icon(&A_NFC_14) == &A_NFC_14);
    /* meta + frame_00 + frame_01 (rejected by size before read) */
    assert(g_storage.file_open_calls == 3);
    assert(g_storage.file_read_calls == 2);
    asset_packs_free();

    /* Mid-sequence empty (0-byte) frame must free prior frames cleanly */
    mock_reset();
    init_full_icon_paths();
    snprintf(momentum_settings.asset_pack, ASSET_PACKS_NAME_LEN, "EmptyFramePack");
    mock_add_animated_icon(
        &g_storage, "/ext/asset_packs/EmptyFramePack/Icons/MainMenu/NFC_14", 14, 14, 6, 2, 1);
    mock_add_node(
        &g_storage,
        "/ext/asset_packs/EmptyFramePack/Icons/MainMenu/NFC_14/frame_01.bm",
        false,
        NULL,
        0,
        false);

    asset_packs_init();
    assert(asset_packs != NULL);
    assert_storage_clean();
    assert(asset_packs_swap_icon(&A_NFC_14) == &A_NFC_14);
    assert(g_storage.file_open_calls == 3);
    assert(g_storage.file_read_calls == 2);
    asset_packs_free();

    printf("  [PASS] animated icon frame size bounds and partial-load cleanup\n");
}

static void test_static_icon_bounds(void) {
    /* file_size == sizeof(StaticIconBmxHeader) (8 bytes, zero payload) */
    mock_reset();
    init_full_icon_paths();
    snprintf(momentum_settings.asset_pack, ASSET_PACKS_NAME_LEN, "HeaderOnlyBmx");
    mock_mkdir_p(&g_storage, "/ext/asset_packs/HeaderOnlyBmx/Icons/Dolphin");
    struct {
        int32_t width;
        int32_t height;
    } __attribute__((packed)) hdr_only = {.width = 91, .height = 55};
    mock_add_node(
        &g_storage,
        "/ext/asset_packs/HeaderOnlyBmx/Icons/Dolphin/DolphinSuccess_91x55.bmx",
        false,
        &hdr_only,
        sizeof(hdr_only),
        false);

    asset_packs_init();
    assert(asset_packs != NULL);
    assert_storage_clean();
    assert(asset_packs_swap_icon(&I_DolphinSuccess_91x55) == &I_DolphinSuccess_91x55);
    assert(g_storage.file_read_calls == 0);
    asset_packs_free();

    /* Oversized static icon rejected before reading */
    mock_reset();
    init_full_icon_paths();
    snprintf(momentum_settings.asset_pack, ASSET_PACKS_NAME_LEN, "OversizedBmx");
    mock_mkdir_p(&g_storage, "/ext/asset_packs/OversizedBmx/Icons/Dolphin");
    mock_add_bmx(
        &g_storage,
        "/ext/asset_packs/OversizedBmx/Icons/Dolphin/DolphinSuccess_91x55.bmx",
        91,
        55,
        1);
    mock_set_reported_size(
        &g_storage,
        "/ext/asset_packs/OversizedBmx/Icons/Dolphin/DolphinSuccess_91x55.bmx",
        sizeof(hdr_only) + ASSET_PACKS_MAX_FRAME_SIZE + 1);

    asset_packs_init();
    assert(asset_packs != NULL);
    assert_storage_clean();
    assert(asset_packs_swap_icon(&I_DolphinSuccess_91x55) == &I_DolphinSuccess_91x55);
    assert(g_storage.file_read_calls == 0);
    asset_packs_free();

    /* Invalid static icon dimensions */
    const struct {
        int32_t w;
        int32_t h;
    } bad_dims[] = {
        {0, 55},
        {-10, 55},
        {UINT16_MAX + 1, 55},
        {91, 0},
        {91, -1},
        {91, UINT16_MAX + 1},
    };
    for(size_t i = 0; i < sizeof(bad_dims) / sizeof(bad_dims[0]); i++) {
        mock_reset();
        init_full_icon_paths();
        snprintf(momentum_settings.asset_pack, ASSET_PACKS_NAME_LEN, "BadDimBmx");
        mock_mkdir_p(&g_storage, "/ext/asset_packs/BadDimBmx/Icons/Dolphin");
        mock_add_bmx(
            &g_storage,
            "/ext/asset_packs/BadDimBmx/Icons/Dolphin/DolphinSuccess_91x55.bmx",
            bad_dims[i].w,
            bad_dims[i].h,
            1);

        asset_packs_init();
        assert(asset_packs != NULL);
        assert_storage_clean();
        assert(asset_packs_swap_icon(&I_DolphinSuccess_91x55) == &I_DolphinSuccess_91x55);
        /* Only header read; frame payload never read */
        assert(g_storage.file_read_calls == 1);
        asset_packs_free();
    }

    printf("  [PASS] static icon size and dimension bounds\n");
}

static void test_font_size_bounds(void) {
    /* Undersized font (<= 23 bytes) rejected before allocation/read */
    mock_reset();
    init_full_icon_paths();
    snprintf(momentum_settings.asset_pack, ASSET_PACKS_NAME_LEN, "SmallFontPack");
    mock_mkdir_p(&g_storage, "/ext/asset_packs/SmallFontPack/Fonts");
    uint8_t tiny[23];
    memset(tiny, 0x11, sizeof(tiny));
    mock_add_node(
        &g_storage,
        "/ext/asset_packs/SmallFontPack/Fonts/Primary.u8f",
        false,
        tiny,
        sizeof(tiny),
        false);

    asset_packs_init();
    assert(asset_packs != NULL);
    assert_storage_clean();
    assert(asset_packs->fonts[FontPrimary] == NULL);
    assert(asset_packs->font_params[FontPrimary] == NULL);
    assert(g_storage.file_read_calls == 0);
    asset_packs_free();

    /* Oversized font (> ASSET_PACKS_MAX_FONT_SIZE) rejected before allocation/read */
    mock_reset();
    init_full_icon_paths();
    snprintf(momentum_settings.asset_pack, ASSET_PACKS_NAME_LEN, "HugeFontPack");
    mock_mkdir_p(&g_storage, "/ext/asset_packs/HugeFontPack/Fonts");
    mock_add_font(&g_storage, "/ext/asset_packs/HugeFontPack/Fonts/Primary.u8f", 10, 8, 2, false);
    mock_set_reported_size(
        &g_storage,
        "/ext/asset_packs/HugeFontPack/Fonts/Primary.u8f",
        ASSET_PACKS_MAX_FONT_SIZE + 1);
    mock_add_font(&g_storage, "/ext/asset_packs/HugeFontPack/Fonts/Secondary.u8f", 9, 7, 1, false);
    mock_set_reported_size(
        &g_storage, "/ext/asset_packs/HugeFontPack/Fonts/Secondary.u8f", 0x100000000ULL);

    asset_packs_init();
    assert(asset_packs != NULL);
    assert_storage_clean();
    assert(asset_packs->fonts[FontPrimary] == NULL);
    assert(asset_packs->fonts[FontSecondary] == NULL);
    assert(g_storage.file_read_calls == 0);
    asset_packs_free();

    printf("  [PASS] font file size bounds\n");
}

static void test_malformed_icon_frames_rejected(void) {
    /* Case 1: 12-byte malformed .bmx (width=16, height=16, compressed_buff_size=65535) */
    static const uint8_t malformed_bmx[] = {
        0x10,
        0x00,
        0x00,
        0x00, /* width = 16 */
        0x10,
        0x00,
        0x00,
        0x00, /* height = 16 */
        0x01,
        0x00,
        0xFF,
        0xFF, /* is_compressed=1, compressed_buff_size=65535 */
    };
    mock_reset();
    init_full_icon_paths();
    snprintf(momentum_settings.asset_pack, ASSET_PACKS_NAME_LEN, "MalformedBmxPack");
    mock_mkdir_p(&g_storage, "/ext/asset_packs/MalformedBmxPack/Icons/Dolphin");
    mock_add_node(
        &g_storage,
        "/ext/asset_packs/MalformedBmxPack/Icons/Dolphin/DolphinSuccess_91x55.bmx",
        false,
        malformed_bmx,
        sizeof(malformed_bmx),
        false);

    asset_packs_init();
    assert(asset_packs != NULL);
    assert_storage_clean();
    assert(asset_packs_swap_icon(&I_DolphinSuccess_91x55) == &I_DolphinSuccess_91x55);
    asset_packs_free();

    /* Case 2: 9-byte malformed uncompressed .bmx (width=128, height=64, 1-byte frame {0x00}) */
    static const uint8_t trunc_uncomp_bmx[] = {
        0x80,
        0x00,
        0x00,
        0x00, /* width = 128 */
        0x40,
        0x00,
        0x00,
        0x00, /* height = 64 */
        0x00, /* is_compressed=0, 0 bitmap bytes */
    };
    mock_reset();
    init_full_icon_paths();
    snprintf(momentum_settings.asset_pack, ASSET_PACKS_NAME_LEN, "TruncUncompBmx");
    mock_mkdir_p(&g_storage, "/ext/asset_packs/TruncUncompBmx/Icons/Passport");
    mock_add_node(
        &g_storage,
        "/ext/asset_packs/TruncUncompBmx/Icons/Passport/passport_128x64.bmx",
        false,
        trunc_uncomp_bmx,
        sizeof(trunc_uncomp_bmx),
        false);

    asset_packs_init();
    assert(asset_packs != NULL);
    assert_storage_clean();
    assert(asset_packs_swap_icon(&I_passport_128x64) == &I_passport_128x64);
    asset_packs_free();

    /* Case 3: 11-byte truncated compressed .bmx (3-byte frame {0x01, 0x00, 0x00}) */
    static const uint8_t trunc_comp_bmx[] = {
        0x10,
        0x00,
        0x00,
        0x00, /* width = 16 */
        0x10,
        0x00,
        0x00,
        0x00, /* height = 16 */
        0x01,
        0x00,
        0x00, /* truncated CompressHeader */
    };
    mock_reset();
    init_full_icon_paths();
    snprintf(momentum_settings.asset_pack, ASSET_PACKS_NAME_LEN, "TruncCompBmx");
    mock_mkdir_p(&g_storage, "/ext/asset_packs/TruncCompBmx/Icons/Dolphin");
    mock_add_node(
        &g_storage,
        "/ext/asset_packs/TruncCompBmx/Icons/Dolphin/DolphinSuccess_91x55.bmx",
        false,
        trunc_comp_bmx,
        sizeof(trunc_comp_bmx),
        false);

    asset_packs_init();
    assert(asset_packs != NULL);
    assert_storage_clean();
    assert(asset_packs_swap_icon(&I_DolphinSuccess_91x55) == &I_DolphinSuccess_91x55);
    asset_packs_free();

    /* Case 4: Oversized decompressed payload in .bmx (decodes to 2048 > 1024 bytes) */
    uint8_t raw_2048[2048];
    memset(raw_2048, 0xAA, sizeof(raw_2048));
    uint8_t oversized_bmx[8 + 256];
    int32_t w128 = 128;
    int32_t h64 = 64;
    memcpy(oversized_bmx, &w128, 4);
    memcpy(oversized_bmx + 4, &h64, 4);
    Compress* comp = compress_alloc(CompressTypeHeatshrink, &compress_config_heatshrink_default);
    size_t enc_size = 0;
    assert(compress_encode(
        comp, raw_2048, sizeof(raw_2048), oversized_bmx + 8, sizeof(oversized_bmx) - 8, &enc_size));
    compress_free(comp);

    mock_reset();
    init_full_icon_paths();
    snprintf(momentum_settings.asset_pack, ASSET_PACKS_NAME_LEN, "ZipBombBmx");
    mock_mkdir_p(&g_storage, "/ext/asset_packs/ZipBombBmx/Icons/Passport");
    mock_add_node(
        &g_storage,
        "/ext/asset_packs/ZipBombBmx/Icons/Passport/passport_128x64.bmx",
        false,
        oversized_bmx,
        8 + enc_size,
        false);

    asset_packs_init();
    assert(asset_packs != NULL);
    assert_storage_clean();
    assert(asset_packs_swap_icon(&I_passport_128x64) == &I_passport_128x64);
    asset_packs_free();

    /* Case 5: Malformed animated .bm frames (after a valid frame_00.bm) */
    const struct {
        const uint8_t* data;
        size_t size;
    } bad_anim_frames[] = {
        {(const uint8_t[]){0x01, 0x00, 0xFF, 0xFF}, 4},
        {(const uint8_t[]){0x01, 0x00, 0x00}, 3},
        {(const uint8_t[]){0x00}, 1},
    };
    for(size_t i = 0; i < sizeof(bad_anim_frames) / sizeof(bad_anim_frames[0]); i++) {
        mock_reset();
        init_full_icon_paths();
        snprintf(momentum_settings.asset_pack, ASSET_PACKS_NAME_LEN, "MalformedAnim");
        mock_add_animated_icon(
            &g_storage, "/ext/asset_packs/MalformedAnim/Icons/MainMenu/NFC_14", 14, 14, 6, 2, 1);
        mock_add_node(
            &g_storage,
            "/ext/asset_packs/MalformedAnim/Icons/MainMenu/NFC_14/frame_01.bm",
            false,
            bad_anim_frames[i].data,
            bad_anim_frames[i].size,
            false);

        asset_packs_init();
        assert(asset_packs != NULL);
        assert_storage_clean();
        assert(asset_packs_swap_icon(&A_NFC_14) == &A_NFC_14);
        asset_packs_free();
    }

    printf("  [PASS] malformed static .bmx and animated .bm frames rejected without over-read\n");
}

static void test_icon_paths_ordering_and_binary_search(void) {
    /* Verify synthetic 171-entry table is strictly sorted case-insensitively */
    init_full_icon_paths();
    for(size_t i = 1; i < FULL_ICON_TABLE_SIZE; i++) {
        assert(strcasecmp(g_full_icon_paths[i - 1].path, g_full_icon_paths[i].path) < 0);
    }

    /* Verify binary search with ASCII characters before and after '/':
     * '-' (0x2D) < '/' (0x2F) < '_' (0x5F) < 'a' (0x61), with uppercase 'A' (0x41) < '_' in raw ASCII */
    DEFINE_STATIC_ICON(I_FooDash);
    DEFINE_STATIC_ICON(I_FooSlash);
    DEFINE_ANIM_ICON(A_FooSlashAnim);
    DEFINE_STATIC_ICON(I_FooUnder);
    DEFINE_STATIC_ICON(I_FooUpper);

    IconPath edge_paths[] = {
        {&I_FooDash, "Foo-Bar/Icon_a"},
        {&A_FooSlashAnim, "Foo/Anim_e"},
        {&I_FooSlash, "Foo/Icon_b"},
        {&I_FooUnder, "Foo_Bar/Icon_c"},
        {&I_FooUpper, "FooA/Icon_d"},
    };
    const size_t edge_count = sizeof(edge_paths) / sizeof(edge_paths[0]);
    qsort(edge_paths, edge_count, sizeof(IconPath), icon_path_cmp);
    for(size_t i = 1; i < edge_count; i++) {
        assert(strcasecmp(edge_paths[i - 1].path, edge_paths[i].path) < 0);
    }

    mock_reset();
    test_icon_paths = edge_paths;
    test_icon_paths_count = edge_count;
    snprintf(momentum_settings.asset_pack, ASSET_PACKS_NAME_LEN, "EdgeBinaryPack");

    /* Valid hits across '-', '/', '_', and 'A' directory prefixes + mixed case */
    mock_mkdir_p(&g_storage, "/ext/asset_packs/EdgeBinaryPack/Icons/foo-bar");
    mock_add_bmx(
        &g_storage, "/ext/asset_packs/EdgeBinaryPack/Icons/foo-bar/icon_a.bmx", 10, 10, 1);

    mock_mkdir_p(&g_storage, "/ext/asset_packs/EdgeBinaryPack/Icons/FOO");
    mock_add_bmx(&g_storage, "/ext/asset_packs/EdgeBinaryPack/Icons/FOO/ICON_B.bmx", 10, 10, 2);
    mock_add_animated_icon(
        &g_storage, "/ext/asset_packs/EdgeBinaryPack/Icons/FOO/anim_e", 14, 14, 6, 2, 2);

    /* Type mismatches: .bmx matching animated path, and directory matching static path */
    mock_add_bmx(&g_storage, "/ext/asset_packs/EdgeBinaryPack/Icons/FOO/Anim_e.bmx", 10, 10, 3);
    mock_add_animated_icon(
        &g_storage, "/ext/asset_packs/EdgeBinaryPack/Icons/FOO/Icon_b", 14, 14, 6, 2, 2);

    mock_mkdir_p(&g_storage, "/ext/asset_packs/EdgeBinaryPack/Icons/Foo_Bar");
    mock_add_bmx(
        &g_storage, "/ext/asset_packs/EdgeBinaryPack/Icons/Foo_Bar/Icon_c.bmx", 10, 10, 4);

    mock_mkdir_p(&g_storage, "/ext/asset_packs/EdgeBinaryPack/Icons/fooa");
    mock_add_bmx(&g_storage, "/ext/asset_packs/EdgeBinaryPack/Icons/fooa/icon_d.bmx", 10, 10, 5);

    /* Non-matching prefixes that must be pruned without opening */
    mock_mkdir_p(&g_storage, "/ext/asset_packs/EdgeBinaryPack/Icons/Fo");
    mock_mkdir_p(&g_storage, "/ext/asset_packs/EdgeBinaryPack/Icons/FooB");

    asset_packs_init();
    assert(asset_packs != NULL);
    assert_storage_clean();
    assert(g_storage.file_open_failed_calls == 0);

    assert(asset_packs_swap_icon(&I_FooDash) != &I_FooDash);
    assert(asset_packs_swap_icon(&I_FooSlash) != &I_FooSlash);
    assert(asset_packs_swap_icon(&I_FooSlash)->frame_count == 1);
    assert(asset_packs_swap_icon(&A_FooSlashAnim) != &A_FooSlashAnim);
    assert(asset_packs_swap_icon(&A_FooSlashAnim)->frame_count == 2);
    assert(asset_packs_swap_icon(&I_FooUnder) != &I_FooUnder);
    assert(asset_packs_swap_icon(&I_FooUpper) != &I_FooUpper);
    /* Exactly 5 icons loaded; type-mismatched Anim_e.bmx and Icon_b/ ignored */
    assert(IconSwapArray_size(asset_packs->icons) == 5);
    /* Only Icons, foo-bar, FOO, Foo_Bar, fooa, Fonts opened as dirs (Fo, FooB, Icon_b pruned) */
    assert(g_storage.dir_open_calls == 6);

    asset_packs_free();
    printf(
        "  [PASS] ICON_PATHS case-insensitive ordering, ASCII '-'/'/'/'_'/'A' prefix & type-mismatch binary search\n");
}

static size_t count_swap_binary_comparisons(const IconSwapArray_t icons, const Icon* requested) {
    size_t lo = 0;
    size_t hi = IconSwapArray_size(icons);
    size_t comps = 0;
    if(hi == 0) return 0;

    const IconSwap* data = IconSwapArray_cget(icons, 0);
    uintptr_t target = (uintptr_t)requested;
    while(lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        uintptr_t current = (uintptr_t)data[mid].original;
        comps++;
        if(current < target) {
            lo = mid + 1;
        } else if(current > target) {
            hi = mid;
        } else {
            break;
        }
    }
    return comps;
}

static void test_swap_icon_sorted_array_and_performance(void) {
    /* Zero overridden icons: must not dereference null array data */
    mock_reset();
    init_full_icon_paths();
    snprintf(momentum_settings.asset_pack, ASSET_PACKS_NAME_LEN, "ZeroIconsPack");
    mock_mkdir_p(&g_storage, "/ext/asset_packs/ZeroIconsPack/Icons");

    asset_packs_init();
    assert(asset_packs != NULL);
    assert(IconSwapArray_size(asset_packs->icons) == 0);
    assert(asset_packs_swap_icon(&I_DolphinSuccess_91x55) == &I_DolphinSuccess_91x55);
    assert(asset_packs_swap_icon(NULL) == NULL);
    asset_packs_free();

    /* Load 64 icons (mix of known + filler icons) and verify sorting, shrink-to-fit, hits/misses */
    mock_reset();
    init_full_icon_paths();
    snprintf(momentum_settings.asset_pack, ASSET_PACKS_NAME_LEN, "LargeSwapPack");

    const Icon* loaded_originals[64];
    size_t loaded_count = 0;
    for(size_t i = 0; i < FULL_ICON_TABLE_SIZE && loaded_count < 64; i++) {
        /* Skip depth-4 TooDeep4_8x8 and animated icons here; load 64 static icons */
        if(g_full_icon_paths[i].icon->frame_count > 1) continue;
        if(strcmp(g_full_icon_paths[i].path, "L1/L2/L3/L4/TooDeep4_8x8") == 0) continue;

        char full_path[MOCK_MAX_PATH];
        snprintf(
            full_path,
            sizeof(full_path),
            "/ext/asset_packs/LargeSwapPack/Icons/%s.bmx",
            g_full_icon_paths[i].path);
        const char* slash = strrchr(full_path, '/');
        assert(slash != NULL);
        char dir_path[MOCK_MAX_PATH];
        size_t dlen = (size_t)(slash - full_path);
        assert(dlen < sizeof(dir_path));
        memcpy(dir_path, full_path, dlen);
        dir_path[dlen] = '\0';
        mock_mkdir_p(&g_storage, dir_path);
        mock_add_bmx(&g_storage, full_path, 8, 8, (uint8_t)(loaded_count + 1));
        loaded_originals[loaded_count++] = g_full_icon_paths[i].icon;
    }
    assert(loaded_count == 64);

    asset_packs_init();
    assert(asset_packs != NULL);
    assert_storage_clean();
    assert(IconSwapArray_size(asset_packs->icons) == loaded_count);
    assert(IconSwapArray_capacity(asset_packs->icons) == loaded_count);

    /* Verify strict ascending order by (uintptr_t)original */
    const IconSwap* items = IconSwapArray_cget(asset_packs->icons, 0);
    for(size_t i = 1; i < loaded_count; i++) {
        assert((uintptr_t)items[i - 1].original < (uintptr_t)items[i].original);
    }

    /* Verify hits on all 64 overridden icons and O(log N) comparison bound (<= 7 for N=64) */
    size_t max_hit_comps = 0;
    for(size_t i = 0; i < loaded_count; i++) {
        const Icon* orig = loaded_originals[i];
        const Icon* swapped = asset_packs_swap_icon(orig);
        assert(swapped != orig);
        assert(swapped->width == 8 && swapped->height == 8);
        size_t comps = count_swap_binary_comparisons(asset_packs->icons, orig);
        if(comps > max_hit_comps) max_hit_comps = comps;
    }
    assert(max_hit_comps <= 7);

    /* Verify misses on non-overridden flash icons and out-of-range pointers */
    size_t max_miss_comps = 0;
    size_t miss_checked = 0;
    for(size_t i = 0; i < FULL_ICON_TABLE_SIZE; i++) {
        const Icon* cand = g_full_icon_paths[i].icon;
        bool is_loaded = false;
        for(size_t j = 0; j < loaded_count; j++) {
            if(loaded_originals[j] == cand) {
                is_loaded = true;
                break;
            }
        }
        if(!is_loaded) {
            assert(asset_packs_swap_icon(cand) == cand);
            size_t comps = count_swap_binary_comparisons(asset_packs->icons, cand);
            if(comps > max_miss_comps) max_miss_comps = comps;
            miss_checked++;
        }
    }
    assert(miss_checked > 0);
    assert(max_miss_comps <= 7);
    assert(asset_packs_swap_icon(NULL) == NULL);
    assert(asset_packs_swap_icon((const Icon*)(FLASH_BASE - 1)) == (const Icon*)(FLASH_BASE - 1));

    /* Timing benchmark: 100,000 mixed hit/miss lookups */
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    uintptr_t sink = 0;
    const size_t iters = 100000;
    for(size_t i = 0; i < iters; i++) {
        const Icon* req = g_full_icon_paths[i % FULL_ICON_TABLE_SIZE].icon;
        sink ^= (uintptr_t)asset_packs_swap_icon(req);
    }
    clock_gettime(CLOCK_MONOTONIC, &t1);
    double elapsed_ms =
        (double)(t1.tv_sec - t0.tv_sec) * 1000.0 + (double)(t1.tv_nsec - t0.tv_nsec) / 1e6;
    assert(sink != 0 || iters == 0);

    printf(
        "  [PASS] IconSwapArray sorted + shrink-to-fit (%zu/%zu): max binary comps hit=%zu miss=%zu (linear=64), %zu lookups in %.2f ms\n",
        IconSwapArray_size(asset_packs->icons),
        IconSwapArray_capacity(asset_packs->icons),
        max_hit_comps,
        max_miss_comps,
        iters,
        elapsed_ms);

    asset_packs_free();
}

int main(void) {
    printf("Running asset_packs host tests:\n");
    test_empty_pack();
    test_watchdogs_equivalent_pack();
    test_depth2_and_depth_limit();
    test_animated_icons_and_close_pairing();
    test_case_insensitive_and_duplicates();
    test_dotfiles_unknown_and_prefix_trap();
    test_empty_icon_paths_ram_exec();
    test_missing_directories();
    test_animated_icon_meta_bounds();
    test_animated_icon_frame_size_bounds();
    test_static_icon_bounds();
    test_font_size_bounds();
    test_malformed_icon_frames_rejected();
    test_icon_paths_ordering_and_binary_search();
    test_swap_icon_sorted_array_and_performance();
    printf("All asset_packs host tests passed!\n");
    return 0;
}
