#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <furi.h>
#include <storage/storage.h>

/* Include the real implementation directly so we can exercise the static
 * animation_storage_load_frames() and animation_storage_free_frames()
 * functions without altering production linkage or public SDK symbols. */
#include "../../../applications/services/desktop/animations/animation_storage.c"

/* ---------- Stubs for unused symbols in animation_storage.c ---------- */

MomentumSettings momentum_settings = {
    .asset_pack = "",
    .anim_speed = 100,
};

const StorageAnimation dolphin_internal[] = {{0}};
const size_t dolphin_internal_size = 0;

const StorageAnimation dolphin_blocking[] = {{0}};
const size_t dolphin_blocking_size = 0;

struct Storage {
    int dummy;
};

static Storage g_storage;

void* furi_record_open(const char* name) {
    UNUSED(name);
    return &g_storage;
}

void furi_record_close(const char* name) {
    UNUSED(name);
}

/* ---------- Instrumented in-memory FatFs/Storage mock ---------- */

#define MAX_MOCK_FILES 128

typedef struct {
    char path[256];
    uint8_t* data;
    size_t size;
    bool is_dir;
    bool short_read;
    size_t short_read_len;
} MockFile;

struct File {
    MockFile* entry;
    size_t pos;
    bool is_open;
};

static MockFile g_files[MAX_MOCK_FILES];
static size_t g_file_count = 0;

typedef struct {
    size_t stat_calls;
    size_t open_calls;
    size_t size_calls;
    size_t read_calls;
    size_t close_calls;
    size_t alloc_calls;
    size_t free_calls;
    size_t open_handles;
    size_t dir_scan_steps;
    bool simulate_fatfs_scan;
} StorageStats;

static StorageStats g_stats;

static void mock_fs_reset(void) {
    for(size_t i = 0; i < g_file_count; ++i) {
        free(g_files[i].data);
        g_files[i].data = NULL;
    }
    g_file_count = 0;
    memset(&g_stats, 0, sizeof(g_stats));
}

static MockFile* mock_fs_add(const char* path, const uint8_t* data, size_t size) {
    assert(g_file_count < MAX_MOCK_FILES);
    MockFile* f = &g_files[g_file_count++];
    memset(f, 0, sizeof(*f));
    snprintf(f->path, sizeof(f->path), "%s", path);
    f->size = size;
    if(size > 0) {
        f->data = malloc(size);
        assert(f->data != NULL);
        if(data) {
            memcpy(f->data, data, size);
        } else {
            for(size_t i = 0; i < size; ++i) {
                f->data[i] = (uint8_t)((i * 31u + g_file_count) & 0xFFu);
            }
        }
    }
    return f;
}

/* Simulates FatFs linear directory scan (f_stat / f_open). */
static MockFile* mock_fs_lookup(const char* path) {
    for(size_t i = 0; i < g_file_count; ++i) {
        g_stats.dir_scan_steps++;
        if(g_stats.simulate_fatfs_scan) {
            /* Touch memory to prevent the compiler from optimizing out scan work. */
            volatile size_t len = strlen(g_files[i].path);
            (void)len;
        }
        if(strcmp(g_files[i].path, path) == 0) {
            return &g_files[i];
        }
    }
    return NULL;
}

File* storage_file_alloc(Storage* storage) {
    UNUSED(storage);
    g_stats.alloc_calls++;
    File* file = calloc(1, sizeof(File));
    assert(file != NULL);
    return file;
}

void storage_file_free(File* file) {
    assert(file != NULL);
    if(file->is_open) {
        storage_file_close(file);
    }
    g_stats.free_calls++;
    free(file);
}

bool storage_file_open(
    File* file,
    const char* path,
    FS_AccessMode access_mode,
    FS_OpenMode open_mode) {
    assert(file != NULL);
    assert(!file->is_open);
    assert(access_mode == FSAM_READ);
    assert(open_mode == FSOM_OPEN_EXISTING);
    g_stats.open_calls++;

    MockFile* entry = mock_fs_lookup(path);
    if(!entry || entry->is_dir) {
        return false;
    }
    file->entry = entry;
    file->pos = 0;
    file->is_open = true;
    g_stats.open_handles++;
    return true;
}

bool storage_file_close(File* file) {
    assert(file != NULL);
    assert(file->is_open);
    file->is_open = false;
    file->entry = NULL;
    file->pos = 0;
    g_stats.close_calls++;
    g_stats.open_handles--;
    return true;
}

uint64_t storage_file_size(File* file) {
    assert(file != NULL);
    assert(file->is_open);
    assert(file->entry != NULL);
    g_stats.size_calls++;
    return (uint64_t)file->entry->size;
}

size_t storage_file_read(File* file, void* buff, size_t bytes_to_read) {
    assert(file != NULL);
    assert(file->is_open);
    assert(file->entry != NULL);
    assert(buff != NULL);
    g_stats.read_calls++;

    size_t avail = file->entry->size - file->pos;
    size_t to_copy = bytes_to_read < avail ? bytes_to_read : avail;
    if(file->entry->short_read && to_copy > file->entry->short_read_len) {
        to_copy = file->entry->short_read_len;
    }
    if(to_copy > 0) {
        memcpy(buff, file->entry->data + file->pos, to_copy);
        file->pos += to_copy;
    }
    return to_copy;
}

FS_Error storage_common_stat(Storage* storage, const char* path, FileInfo* fileinfo) {
    UNUSED(storage);
    g_stats.stat_calls++;
    MockFile* entry = mock_fs_lookup(path);
    if(!entry) {
        return FSE_NOT_EXIST;
    }
    if(fileinfo) {
        fileinfo->size = (uint64_t)entry->size;
        fileinfo->flags = entry->is_dir ? 1 : 0;
    }
    return FSE_OK;
}

FS_Error storage_sd_status(Storage* storage) {
    UNUSED(storage);
    return FSE_OK;
}

/* ---------- Minimal in-memory FlipperFormat reader backed by mock_fs ---------- */

struct FlipperFormat {
    const char* data;
    size_t size;
    size_t pos;
    bool strict;
};

FlipperFormat* flipper_format_buffered_file_alloc(Storage* storage) {
    UNUSED(storage);
    FlipperFormat* ff = calloc(1, sizeof(FlipperFormat));
    assert(ff != NULL);
    return ff;
}

void flipper_format_free(FlipperFormat* ff) {
    free(ff);
}

void flipper_format_set_strict_mode(FlipperFormat* ff, bool strict) {
    assert(ff != NULL);
    ff->strict = strict;
}

bool flipper_format_buffered_file_open_existing(FlipperFormat* ff, const char* path) {
    assert(ff != NULL);
    MockFile* entry = mock_fs_lookup(path);
    if(!entry || entry->is_dir) {
        return false;
    }
    ff->data = (const char*)entry->data;
    ff->size = entry->size;
    ff->pos = 0;
    return true;
}

static bool ff_next_key_value(
    FlipperFormat* ff,
    const char* key,
    bool consume,
    const char** val_start,
    size_t* val_len) {
    assert(ff != NULL);
    if(!ff->data) return false;

    size_t saved_pos = ff->pos;
    size_t key_len = strlen(key);

    while(ff->pos < ff->size) {
        size_t line_start = ff->pos;
        size_t line_end = line_start;
        while(line_end < ff->size && ff->data[line_end] != '\n') {
            line_end++;
        }
        size_t next_pos = (line_end < ff->size) ? (line_end + 1) : line_end;
        while(line_end > line_start && ff->data[line_end - 1] == '\r') {
            line_end--;
        }

        size_t len = line_end - line_start;
        if(len == 0 || ff->data[line_start] == '#') {
            ff->pos = next_pos;
            continue;
        }

        const char* line = ff->data + line_start;
        const char* colon = memchr(line, ':', len);
        if(colon && (size_t)(colon - line) == key_len && memcmp(line, key, key_len) == 0) {
            const char* v = colon + 1;
            const char* end = line + len;
            while(v < end && (*v == ' ' || *v == '\t')) {
                v++;
            }
            *val_start = v;
            *val_len = (size_t)(end - v);
            ff->pos = consume ? next_pos : saved_pos;
            return true;
        }

        if(ff->strict) {
            ff->pos = saved_pos;
            return false;
        }
        ff->pos = next_pos;
    }

    ff->pos = saved_pos;
    return false;
}

bool flipper_format_read_header(FlipperFormat* ff, FuriString* filetype, uint32_t* version) {
    if(!flipper_format_read_string(ff, "Filetype", filetype)) return false;
    if(!flipper_format_read_uint32(ff, "Version", version, 1)) return false;
    return true;
}

bool flipper_format_read_string(FlipperFormat* ff, const char* key, FuriString* data) {
    const char* v = NULL;
    size_t len = 0;
    if(!ff_next_key_value(ff, key, true, &v, &len)) return false;
    char* buf = malloc(len + 1);
    assert(buf != NULL);
    memcpy(buf, v, len);
    buf[len] = '\0';
    furi_string_set_str(data, buf);
    free(buf);
    return true;
}

bool flipper_format_read_uint32(
    FlipperFormat* ff,
    const char* key,
    uint32_t* data,
    const uint32_t data_size) {
    const char* v = NULL;
    size_t len = 0;
    if(!ff_next_key_value(ff, key, true, &v, &len)) return false;

    char* buf = malloc(len + 1);
    assert(buf != NULL);
    memcpy(buf, v, len);
    buf[len] = '\0';

    char* p = buf;
    bool ok = true;
    for(uint32_t i = 0; i < data_size; ++i) {
        while(*p == ' ' || *p == '\t') {
            p++;
        }
        if(*p == '\0' || *p == '-') {
            ok = false;
            break;
        }
        char* endp = NULL;
        unsigned long val = strtoul(p, &endp, 10);
        if(endp == p) {
            ok = false;
            break;
        }
        data[i] = (uint32_t)val;
        p = endp;
    }
    free(buf);
    return ok;
}

bool flipper_format_read_int32(
    FlipperFormat* ff,
    const char* key,
    int32_t* data,
    const uint32_t data_size) {
    const char* v = NULL;
    size_t len = 0;
    if(!ff_next_key_value(ff, key, true, &v, &len)) return false;

    char* buf = malloc(len + 1);
    assert(buf != NULL);
    memcpy(buf, v, len);
    buf[len] = '\0';

    char* p = buf;
    bool ok = true;
    for(uint32_t i = 0; i < data_size; ++i) {
        while(*p == ' ' || *p == '\t') {
            p++;
        }
        if(*p == '\0') {
            ok = false;
            break;
        }
        char* endp = NULL;
        long val = strtol(p, &endp, 10);
        if(endp == p) {
            ok = false;
            break;
        }
        data[i] = (int32_t)val;
        p = endp;
    }
    free(buf);
    return ok;
}

bool flipper_format_get_value_count(FlipperFormat* ff, const char* key, uint32_t* count) {
    const char* v = NULL;
    size_t len = 0;
    if(!ff_next_key_value(ff, key, false, &v, &len)) return false;

    uint32_t n = 0;
    size_t i = 0;
    while(i < len) {
        while(i < len && (v[i] == ' ' || v[i] == '\t')) {
            i++;
        }
        if(i < len) {
            n++;
            while(i < len && v[i] != ' ' && v[i] != '\t') {
                i++;
            }
        }
    }
    *count = n;
    return true;
}

static void mock_fs_add_str(const char* path, const char* text) {
    mock_fs_add(path, (const uint8_t*)text, strlen(text));
}

static void mock_fs_add_manifest(const char* anim_name) {
    char manifest[512];
    snprintf(
        manifest,
        sizeof(manifest),
        "Filetype: Flipper Animation Manifest\n"
        "Version: 1\n"
        "\n"
        "Name: %s\n"
        "Min butthurt: 0\n"
        "Max butthurt: 14\n"
        "Min level: 1\n"
        "Max level: 30\n"
        "Weight: 8\n",
        anim_name);
    mock_fs_add_str("/ext/dolphin/manifest.txt", manifest);
}

/* ---------- Test cases ---------- */

static size_t make_valid_compressed_frame(
    uint8_t width,
    uint8_t height,
    uint8_t seed,
    uint8_t* out,
    size_t out_cap) {
    size_t bitmap_bytes = ROUND_UP_TO(width, 8) * (size_t)height;
    uint8_t raw[COMPRESS_ICON_MAX_DECODED_SIZE];
    assert(bitmap_bytes <= sizeof(raw));
    for(size_t i = 0; i < bitmap_bytes; ++i) {
        raw[i] = (uint8_t)((i % 16 < 8) ? seed : (uint8_t)(seed ^ 0xFFu));
    }

    Compress* comp = compress_alloc(CompressTypeHeatshrink, &compress_config_heatshrink_default);
    assert(comp != NULL);
    size_t encoded_size = 0;
    bool ok = compress_encode(comp, raw, bitmap_bytes, out, out_cap, &encoded_size);
    compress_free(comp);
    assert(ok && encoded_size > 0);
    return encoded_size;
}

static MockFile* mock_fs_add_valid_frame(const char* path, uint8_t width, uint8_t height, uint8_t seed) {
    uint8_t encoded[COMPRESS_ICON_MAX_DECODED_SIZE + 64];
    size_t encoded_size =
        make_valid_compressed_frame(width, height, seed, encoded, sizeof(encoded));
    return mock_fs_add(path, encoded, encoded_size);
}

static void test_valid_frames_and_exact_boundary(void) {
    mock_fs_reset();
    snprintf(ANIMATION_DIR, sizeof(ANIMATION_DIR), "/ext/dolphin");

    const uint8_t width = 128;
    const uint8_t height = 64;
    const size_t max_filesize = ROUND_UP_TO(width, 8) * height + 1; /* 1025 */

    uint8_t frame0[COMPRESS_ICON_MAX_DECODED_SIZE + 64];
    size_t frame0_size = make_valid_compressed_frame(width, height, 0x10u, frame0, sizeof(frame0));
    uint8_t frame1[COMPRESS_ICON_MAX_DECODED_SIZE + 64];
    size_t frame1_size = make_valid_compressed_frame(width, height, 0xA0u, frame1, sizeof(frame1));
    uint8_t* frame2 = malloc(max_filesize);
    assert(frame2 != NULL);
    frame2[0] = 0x00; /* uncompressed */
    for(size_t i = 1; i < max_filesize; ++i)
        frame2[i] = (uint8_t)(i & 0xFFu);

    mock_fs_add("/ext/dolphin/TestValid/frame_0.bm", frame0, frame0_size);
    mock_fs_add("/ext/dolphin/TestValid/frame_1.bm", frame1, frame1_size);
    mock_fs_add("/ext/dolphin/TestValid/frame_2.bm", frame2, max_filesize);

    BubbleAnimation anim;
    memset(&anim, 0, sizeof(anim));
    anim.passive_frames = 2;
    anim.active_frames = 1;
    uint32_t order[3] = {0, 1, 2};

    bool ok = animation_storage_load_frames(&g_storage, "TestValid", &anim, order, width, height);
    assert(ok);
    assert(anim.icon_animation.frame_count == 3);
    assert(anim.icon_animation.width == width);
    assert(anim.icon_animation.height == height);
    assert(memcmp(anim.icon_animation.frames[0], frame0, frame0_size) == 0);
    assert(memcmp(anim.icon_animation.frames[1], frame1, frame1_size) == 0);
    assert(memcmp(anim.icon_animation.frames[2], frame2, max_filesize) == 0);

    assert(g_stats.stat_calls == 0);
    assert(g_stats.open_calls == 3);
    assert(g_stats.size_calls == 3);
    assert(g_stats.read_calls == 3);
    assert(g_stats.close_calls == 3);
    assert(g_stats.open_handles == 0);
    assert(g_stats.alloc_calls == 1);
    assert(g_stats.free_calls == 1);

    animation_storage_free_frames(&anim);
    free(frame2);
    printf("PASS: test_valid_frames_and_exact_boundary\n");
}

static void test_missing_frame_first_and_middle(void) {
    /* Case 1: missing first frame */
    mock_fs_reset();
    snprintf(ANIMATION_DIR, sizeof(ANIMATION_DIR), "/ext/dolphin");

    BubbleAnimation anim;
    memset(&anim, 0, sizeof(anim));
    anim.passive_frames = 2;
    anim.active_frames = 0;
    uint32_t order2[2] = {0, 1};

    bool ok = animation_storage_load_frames(&g_storage, "Missing0", &anim, order2, 128, 64);
    assert(!ok);
    assert(g_stats.stat_calls == 0);
    assert(g_stats.open_calls == 1);
    assert(g_stats.size_calls == 0);
    assert(g_stats.close_calls == 0);
    assert(g_stats.open_handles == 0);
    assert(g_stats.alloc_calls == g_stats.free_calls);

    /* Case 2: missing middle frame after frame_0 and frame_1 succeeded */
    mock_fs_reset();
    mock_fs_add_valid_frame("/ext/dolphin/Missing2/frame_0.bm", 128, 64, 1);
    mock_fs_add_valid_frame("/ext/dolphin/Missing2/frame_1.bm", 128, 64, 2);
    /* frame_2.bm intentionally omitted */
    mock_fs_add_valid_frame("/ext/dolphin/Missing2/frame_3.bm", 128, 64, 3);

    memset(&anim, 0, sizeof(anim));
    anim.passive_frames = 4;
    anim.active_frames = 0;
    uint32_t order4[4] = {0, 1, 2, 3};

    ok = animation_storage_load_frames(&g_storage, "Missing2", &anim, order4, 128, 64);
    assert(!ok);
    assert(g_stats.stat_calls == 0);
    assert(g_stats.open_calls == 3);
    assert(g_stats.size_calls == 2);
    assert(g_stats.close_calls == 2);
    assert(g_stats.open_handles == 0);
    assert(g_stats.alloc_calls == g_stats.free_calls);

    /* Case 3: directory path instead of file */
    mock_fs_reset();
    MockFile* dir = mock_fs_add("/ext/dolphin/DirFrame/frame_0.bm", NULL, 0);
    dir->is_dir = true;

    memset(&anim, 0, sizeof(anim));
    anim.passive_frames = 1;
    anim.active_frames = 0;
    uint32_t order1[1] = {0};

    ok = animation_storage_load_frames(&g_storage, "DirFrame", &anim, order1, 128, 64);
    assert(!ok);
    assert(g_stats.stat_calls == 0);
    assert(g_stats.open_calls == 1);
    assert(g_stats.size_calls == 0);
    assert(g_stats.open_handles == 0);

    printf("PASS: test_missing_frame_first_and_middle\n");
}

static void test_empty_frame_rejected(void) {
    mock_fs_reset();
    snprintf(ANIMATION_DIR, sizeof(ANIMATION_DIR), "/ext/dolphin");

    mock_fs_add_valid_frame("/ext/dolphin/Empty1/frame_0.bm", 128, 64, 1);
    mock_fs_add("/ext/dolphin/Empty1/frame_1.bm", NULL, 0);

    BubbleAnimation anim;
    memset(&anim, 0, sizeof(anim));
    anim.passive_frames = 2;
    anim.active_frames = 0;
    uint32_t order[2] = {0, 1};

    bool ok = animation_storage_load_frames(&g_storage, "Empty1", &anim, order, 128, 64);
    assert(!ok);
    assert(g_stats.stat_calls == 0);
    assert(g_stats.open_calls == 2);
    assert(g_stats.size_calls == 2);
    assert(g_stats.read_calls == 1); /* frame_1 rejected before malloc/read */
    assert(g_stats.close_calls == 2);
    assert(g_stats.open_handles == 0);
    assert(g_stats.alloc_calls == g_stats.free_calls);

    printf("PASS: test_empty_frame_rejected\n");
}

static void test_oversized_frame_rejected(void) {
    mock_fs_reset();
    snprintf(ANIMATION_DIR, sizeof(ANIMATION_DIR), "/ext/dolphin");

    const uint8_t width = 128;
    const uint8_t height = 64;
    const size_t max_filesize = ROUND_UP_TO(width, 8) * height + 1; /* 1025 */

    mock_fs_add_valid_frame("/ext/dolphin/Oversized/frame_0.bm", width, height, 1);
    mock_fs_add("/ext/dolphin/Oversized/frame_1.bm", NULL, max_filesize + 1);

    BubbleAnimation anim;
    memset(&anim, 0, sizeof(anim));
    anim.passive_frames = 2;
    anim.active_frames = 0;
    uint32_t order[2] = {0, 1};

    bool ok = animation_storage_load_frames(&g_storage, "Oversized", &anim, order, width, height);
    assert(!ok);
    assert(g_stats.stat_calls == 0);
    assert(g_stats.open_calls == 2);
    assert(g_stats.size_calls == 2);
    assert(g_stats.read_calls == 1); /* frame_1 rejected before malloc/read */
    assert(g_stats.close_calls == 2);
    assert(g_stats.open_handles == 0);
    assert(g_stats.alloc_calls == g_stats.free_calls);

    printf("PASS: test_oversized_frame_rejected\n");
}

static void test_short_read_closes_and_cleans_up(void) {
    mock_fs_reset();
    snprintf(ANIMATION_DIR, sizeof(ANIMATION_DIR), "/ext/dolphin");

    mock_fs_add_valid_frame("/ext/dolphin/ShortRead/frame_0.bm", 128, 64, 1);
    MockFile* f1 = mock_fs_add_valid_frame("/ext/dolphin/ShortRead/frame_1.bm", 128, 64, 2);
    f1->short_read = true;
    f1->short_read_len = 8;

    BubbleAnimation anim;
    memset(&anim, 0, sizeof(anim));
    anim.passive_frames = 2;
    anim.active_frames = 0;
    uint32_t order[2] = {0, 1};

    bool ok = animation_storage_load_frames(&g_storage, "ShortRead", &anim, order, 128, 64);
    assert(!ok);
    assert(g_stats.stat_calls == 0);
    assert(g_stats.open_calls == 2);
    assert(g_stats.size_calls == 2);
    assert(g_stats.read_calls == 2);
    assert(g_stats.close_calls == 2);
    assert(g_stats.open_handles == 0);
    assert(g_stats.alloc_calls == g_stats.free_calls);

    printf("PASS: test_short_read_closes_and_cleans_up\n");
}

static void test_malformed_frames_rejected(void) {
    snprintf(ANIMATION_DIR, sizeof(ANIMATION_DIR), "/ext/dolphin");

    /* Oversized compressed_buff_size (65535), truncated 3-byte header, 1-byte uncompressed */
    const struct {
        const uint8_t* data;
        size_t size;
    } bad_frames[] = {
        {(const uint8_t[]){0x01, 0x00, 0xFF, 0xFF}, 4},
        {(const uint8_t[]){0x01, 0x00, 0x00}, 3},
        {(const uint8_t[]){0x00}, 1},
        {(const uint8_t[]){0x01, 0x00, 0x00, 0x00}, 4},
    };

    for(size_t c = 0; c < sizeof(bad_frames) / sizeof(bad_frames[0]); ++c) {
        mock_fs_reset();
        mock_fs_add_valid_frame("/ext/dolphin/Malformed/frame_0.bm", 128, 64, 1);
        mock_fs_add(
            "/ext/dolphin/Malformed/frame_1.bm", bad_frames[c].data, bad_frames[c].size);

        BubbleAnimation anim;
        memset(&anim, 0, sizeof(anim));
        anim.passive_frames = 2;
        anim.active_frames = 0;
        uint32_t order[2] = {0, 1};

        bool ok = animation_storage_load_frames(&g_storage, "Malformed", &anim, order, 128, 64);
        assert(!ok);
        assert(g_stats.stat_calls == 0);
        assert(g_stats.open_calls == 2);
        assert(g_stats.close_calls == 2);
        assert(g_stats.open_handles == 0);
        assert(g_stats.alloc_calls == g_stats.free_calls);
    }

    /* Oversized decompressed payload (valid heatshrink stream decoding to 2048 > 1024 bytes) */
    uint8_t raw_2048[2048];
    memset(raw_2048, 0xAA, sizeof(raw_2048));
    uint8_t enc_2048[256];
    Compress* comp = compress_alloc(CompressTypeHeatshrink, &compress_config_heatshrink_default);
    size_t enc_2048_size = 0;
    assert(compress_encode(comp, raw_2048, sizeof(raw_2048), enc_2048, sizeof(enc_2048), &enc_2048_size));
    compress_free(comp);

    mock_fs_reset();
    mock_fs_add_valid_frame("/ext/dolphin/ZipBomb/frame_0.bm", 128, 64, 1);
    mock_fs_add("/ext/dolphin/ZipBomb/frame_1.bm", enc_2048, enc_2048_size);

    BubbleAnimation anim;
    memset(&anim, 0, sizeof(anim));
    anim.passive_frames = 2;
    anim.active_frames = 0;
    uint32_t order[2] = {0, 1};

    bool ok = animation_storage_load_frames(&g_storage, "ZipBomb", &anim, order, 128, 64);
    assert(!ok);
    assert(g_stats.open_handles == 0);
    assert(g_stats.alloc_calls == g_stats.free_calls);

    printf("PASS: test_malformed_frames_rejected\n");
}

static void benchmark_sad_song_63_frames(void) {
    mock_fs_reset();
    snprintf(ANIMATION_DIR, sizeof(ANIMATION_DIR), "/ext/dolphin");
    g_stats.simulate_fatfs_scan = true;

    const size_t num_frames = 63;
    char path[256];
    uint32_t order[63];
    for(size_t i = 0; i < num_frames; ++i) {
        snprintf(path, sizeof(path), "/ext/dolphin/L1_Sad_song_128x64/frame_%zu.bm", i);
        mock_fs_add_valid_frame(path, 128, 64, (uint8_t)(i + 1));
        order[i] = (uint32_t)i;
    }

    const size_t iters = 200;
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);

    for(size_t it = 0; it < iters; ++it) {
        BubbleAnimation anim;
        memset(&anim, 0, sizeof(anim));
        anim.passive_frames = 31;
        anim.active_frames = 32;

        bool ok =
            animation_storage_load_frames(&g_storage, "L1_Sad_song_128x64", &anim, order, 128, 64);
        assert(ok);
        assert(anim.icon_animation.frame_count == num_frames);
        animation_storage_free_frames(&anim);
    }

    clock_gettime(CLOCK_MONOTONIC, &t1);
    double elapsed_ms =
        ((double)(t1.tv_sec - t0.tv_sec) * 1e3) + ((double)(t1.tv_nsec - t0.tv_nsec) * 1e-6);

    assert(g_stats.stat_calls == 0);
    assert(g_stats.open_calls == num_frames * iters);
    assert(g_stats.size_calls == num_frames * iters);
    assert(g_stats.close_calls == num_frames * iters);
    assert(g_stats.open_handles == 0);

    printf(
        "BENCH L1_Sad_song_128x64 (63 frames x %zu iters): %.2f ms total (%.3f ms/load), "
        "f_stat=%zu, f_open=%zu, f_size=%zu, dir_scan_steps/load=%zu\n",
        iters,
        elapsed_ms,
        elapsed_ms / (double)iters,
        g_stats.stat_calls / iters,
        g_stats.open_calls / iters,
        g_stats.size_calls / iters,
        g_stats.dir_scan_steps / iters);
}

static void test_find_animation_valid_with_bubbles(void) {
    mock_fs_reset();
    mock_fs_add_manifest("GoodAnim");
    mock_fs_add_str(
        "/ext/dolphin/GoodAnim/meta.txt",
        "Filetype: Flipper Animation\n"
        "Version: 1\n"
        "Width: 128\n"
        "Height: 64\n"
        "Passive frames: 1\n"
        "Active frames: 1\n"
        "Frames order: 0 1\n"
        "Active cycles: 1\n"
        "Frame rate: 2\n"
        "Duration: 3600\n"
        "Active cooldown: 10\n"
        "Bubble slots: 1\n"
        "Slot: 0\n"
        "X: 10\n"
        "Y: 20\n"
        "Text: Hello\n"
        "AlignH: Left\n"
        "AlignV: Top\n"
        "StartFrame: 0\n"
        "EndFrame: 1\n");
    mock_fs_add_valid_frame("/ext/dolphin/GoodAnim/frame_0.bm", 128, 64, 0x11u);
    mock_fs_add_valid_frame("/ext/dolphin/GoodAnim/frame_1.bm", 128, 64, 0x22u);

    StorageAnimation* anim = animation_storage_find_animation("GoodAnim");
    assert(anim != NULL);
    const BubbleAnimation* ba = animation_storage_get_bubble_animation(anim);
    assert(ba != NULL);
    assert(ba->passive_frames == 1);
    assert(ba->active_frames == 1);
    assert(ba->icon_animation.frame_count == 2);
    assert(ba->frame_bubble_sequences_count == 1);
    animation_storage_free_storage_animation(&anim);
    assert(anim == NULL);

    printf("PASS: test_find_animation_valid_with_bubbles\n");
}

static void test_frame_count_truncation_rejected(void) {
    /* Case 1a: Passive frames (200) + Active frames (60) = 260 truncates to uint8_t (4) */
    mock_fs_reset();
    mock_fs_add_manifest("TruncAnim");
    mock_fs_add_str(
        "/ext/dolphin/TruncAnim/meta.txt",
        "Filetype: Flipper Animation\n"
        "Version: 1\n"
        "Width: 128\n"
        "Height: 64\n"
        "Passive frames: 200\n"
        "Active frames: 60\n"
        "Frames order: 0 1 2 3\n"
        "Active cycles: 1\n"
        "Frame rate: 2\n"
        "Duration: 3600\n"
        "Active cooldown: 10\n"
        "Bubble slots: 0\n");

    StorageAnimation* anim = animation_storage_find_animation("TruncAnim");
    assert(anim == NULL);

    /* Case 1b: Passive frames (200) + Active frames (56) = 256 wraps uint8_t to 0 */
    mock_fs_reset();
    mock_fs_add_manifest("Wrap256Anim");
    mock_fs_add_str(
        "/ext/dolphin/Wrap256Anim/meta.txt",
        "Filetype: Flipper Animation\n"
        "Version: 1\n"
        "Width: 128\n"
        "Height: 64\n"
        "Passive frames: 200\n"
        "Active frames: 56\n"
        "Frames order:\n"
        "Active cycles: 1\n"
        "Frame rate: 2\n"
        "Duration: 3600\n"
        "Active cooldown: 10\n"
        "Bubble slots: 0\n");

    anim = animation_storage_find_animation("Wrap256Anim");
    assert(anim == NULL);

    /* Case 1c: Passive frames > 255 (257 truncates to 1) */
    mock_fs_reset();
    mock_fs_add_manifest("OverflowPassive");
    mock_fs_add_str(
        "/ext/dolphin/OverflowPassive/meta.txt",
        "Filetype: Flipper Animation\n"
        "Version: 1\n"
        "Width: 128\n"
        "Height: 64\n"
        "Passive frames: 257\n"
        "Active frames: 0\n"
        "Frames order: 0\n"
        "Active cycles: 1\n"
        "Frame rate: 2\n"
        "Duration: 3600\n"
        "Active cooldown: 10\n"
        "Bubble slots: 0\n");
    mock_fs_add("/ext/dolphin/OverflowPassive/frame_0.bm", NULL, 16);

    anim = animation_storage_find_animation("OverflowPassive");
    assert(anim == NULL);

    /* Case 1d: Passive frames == 0 && Active frames == 0 */
    mock_fs_reset();
    mock_fs_add_manifest("ZeroFrames");
    mock_fs_add_str(
        "/ext/dolphin/ZeroFrames/meta.txt",
        "Filetype: Flipper Animation\n"
        "Version: 1\n"
        "Width: 128\n"
        "Height: 64\n"
        "Passive frames: 0\n"
        "Active frames: 0\n"
        "Frames order:\n"
        "Active cycles: 1\n"
        "Frame rate: 2\n"
        "Duration: 3600\n"
        "Active cooldown: 10\n"
        "Bubble slots: 0\n");

    anim = animation_storage_find_animation("ZeroFrames");
    assert(anim == NULL);

    printf("PASS: test_frame_count_truncation_rejected\n");
}

static void test_max_frame_count_255_and_load_frames_bounds(void) {
    mock_fs_reset();
    snprintf(ANIMATION_DIR, sizeof(ANIMATION_DIR), "/ext/dolphin");

    /* Direct test: frame_order_count == 0 rejected */
    BubbleAnimation anim;
    memset(&anim, 0, sizeof(anim));
    anim.passive_frames = 0;
    anim.active_frames = 0;
    uint32_t dummy_order[1] = {0};
    assert(!animation_storage_load_frames(&g_storage, "Zero", &anim, dummy_order, 128, 64));

    /* Direct test: frame_order_count > UINT8_MAX (260) rejected before reading frame_order */
    memset(&anim, 0, sizeof(anim));
    anim.passive_frames = 200;
    anim.active_frames = 60;
    uint32_t small_order[4] = {0, 1, 2, 3};
    assert(!animation_storage_load_frames(&g_storage, "Over255", &anim, small_order, 128, 64));

    /* Direct test: max_frame_count == 255 rejected (would wrap uint8_t frame_count to 0) */
    memset(&anim, 0, sizeof(anim));
    anim.passive_frames = 255;
    anim.active_frames = 0;
    uint32_t order255[255];
    for(size_t i = 0; i < 255; ++i) {
        order255[i] = (uint32_t)i;
    }
    order255[254] = 255;
    assert(!animation_storage_load_frames(&g_storage, "Max255", &anim, order255, 128, 64));
    assert(anim.icon_animation.frame_count == 0);
    assert(anim.icon_animation.frames == NULL);

    printf("PASS: test_max_frame_count_255_and_load_frames_bounds\n");
}

static void test_extra_bubble_slot_rejected(void) {
    /* Case 2: Extra ascending Slot exceeds Bubble slots: 1 */
    mock_fs_reset();
    mock_fs_add_manifest("BubbleAnim");
    mock_fs_add_str(
        "/ext/dolphin/BubbleAnim/meta.txt",
        "Filetype: Flipper Animation\n"
        "Version: 1\n"
        "Width: 128\n"
        "Height: 64\n"
        "Passive frames: 1\n"
        "Active frames: 0\n"
        "Frames order: 0\n"
        "Active cycles: 1\n"
        "Frame rate: 2\n"
        "Duration: 3600\n"
        "Active cooldown: 10\n"
        "Bubble slots: 1\n"
        "Slot: 0\n"
        "X: 10\n"
        "Y: 20\n"
        "Text: First\n"
        "AlignH: Left\n"
        "AlignV: Top\n"
        "StartFrame: 0\n"
        "EndFrame: 0\n"
        "Slot: 1\n"
        "X: 10\n"
        "Y: 20\n"
        "Text: Extra\n"
        "AlignH: Left\n"
        "AlignV: Top\n"
        "StartFrame: 0\n"
        "EndFrame: 0\n");
    mock_fs_add("/ext/dolphin/BubbleAnim/frame_0.bm", NULL, 16);

    StorageAnimation* anim = animation_storage_find_animation("BubbleAnim");
    assert(anim == NULL);

    /* Also test non-ascending extra Slot: 5 after valid Slot: 0 */
    mock_fs_reset();
    mock_fs_add_manifest("BubbleSkipAnim");
    mock_fs_add_str(
        "/ext/dolphin/BubbleSkipAnim/meta.txt",
        "Filetype: Flipper Animation\n"
        "Version: 1\n"
        "Width: 128\n"
        "Height: 64\n"
        "Passive frames: 1\n"
        "Active frames: 0\n"
        "Frames order: 0\n"
        "Active cycles: 1\n"
        "Frame rate: 2\n"
        "Duration: 3600\n"
        "Active cooldown: 10\n"
        "Bubble slots: 1\n"
        "Slot: 0\n"
        "X: 10\n"
        "Y: 20\n"
        "Text: First\n"
        "AlignH: Left\n"
        "AlignV: Top\n"
        "StartFrame: 0\n"
        "EndFrame: 0\n"
        "Slot: 5\n");
    mock_fs_add("/ext/dolphin/BubbleSkipAnim/frame_0.bm", NULL, 16);

    anim = animation_storage_find_animation("BubbleSkipAnim");
    assert(anim == NULL);

    printf("PASS: test_extra_bubble_slot_rejected\n");
}

int main(void) {
    test_valid_frames_and_exact_boundary();
    test_missing_frame_first_and_middle();
    test_empty_frame_rejected();
    test_oversized_frame_rejected();
    test_short_read_closes_and_cleans_up();
    test_find_animation_valid_with_bubbles();
    test_frame_count_truncation_rejected();
    test_max_frame_count_255_and_load_frames_bounds();
    test_extra_bubble_slot_rejected();
    test_malformed_frames_rejected();
    benchmark_sad_song_63_frames();
    mock_fs_reset();
    printf("All animation_storage host tests passed.\n");
    return 0;
}
