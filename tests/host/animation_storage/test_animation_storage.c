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

FlipperFormat* flipper_format_buffered_file_alloc(Storage* storage) {
    UNUSED(storage);
    return NULL;
}
void flipper_format_free(FlipperFormat* ff) {
    UNUSED(ff);
}
void flipper_format_set_strict_mode(FlipperFormat* ff, bool strict) {
    UNUSED(ff);
    UNUSED(strict);
}
bool flipper_format_buffered_file_open_existing(FlipperFormat* ff, const char* path) {
    UNUSED(ff);
    UNUSED(path);
    return false;
}
bool flipper_format_read_header(FlipperFormat* ff, FuriString* filetype, uint32_t* version) {
    UNUSED(ff);
    UNUSED(filetype);
    UNUSED(version);
    return false;
}
bool flipper_format_read_string(FlipperFormat* ff, const char* key, FuriString* data) {
    UNUSED(ff);
    UNUSED(key);
    UNUSED(data);
    return false;
}
bool flipper_format_read_uint32(
    FlipperFormat* ff,
    const char* key,
    uint32_t* data,
    const uint32_t data_size) {
    UNUSED(ff);
    UNUSED(key);
    UNUSED(data);
    UNUSED(data_size);
    return false;
}
bool flipper_format_read_int32(
    FlipperFormat* ff,
    const char* key,
    int32_t* data,
    const uint32_t data_size) {
    UNUSED(ff);
    UNUSED(key);
    UNUSED(data);
    UNUSED(data_size);
    return false;
}
bool flipper_format_get_value_count(FlipperFormat* ff, const char* key, uint32_t* count) {
    UNUSED(ff);
    UNUSED(key);
    UNUSED(count);
    return false;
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

/* ---------- Test cases ---------- */

static void test_valid_frames_and_exact_boundary(void) {
    mock_fs_reset();
    snprintf(ANIMATION_DIR, sizeof(ANIMATION_DIR), "/ext/dolphin");

    const uint8_t width = 128;
    const uint8_t height = 64;
    const size_t max_filesize = ROUND_UP_TO(width, 8) * height + 1; /* 1025 */

    uint8_t frame0[16];
    uint8_t frame1[256];
    uint8_t* frame2 = malloc(max_filesize);
    assert(frame2 != NULL);
    for(size_t i = 0; i < sizeof(frame0); ++i)
        frame0[i] = (uint8_t)(0x10u + i);
    for(size_t i = 0; i < sizeof(frame1); ++i)
        frame1[i] = (uint8_t)(0xA0u ^ i);
    for(size_t i = 0; i < max_filesize; ++i)
        frame2[i] = (uint8_t)(i & 0xFFu);

    mock_fs_add("/ext/dolphin/TestValid/frame_0.bm", frame0, sizeof(frame0));
    mock_fs_add("/ext/dolphin/TestValid/frame_1.bm", frame1, sizeof(frame1));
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
    assert(memcmp(anim.icon_animation.frames[0], frame0, sizeof(frame0)) == 0);
    assert(memcmp(anim.icon_animation.frames[1], frame1, sizeof(frame1)) == 0);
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
    mock_fs_add("/ext/dolphin/Missing2/frame_0.bm", NULL, 64);
    mock_fs_add("/ext/dolphin/Missing2/frame_1.bm", NULL, 64);
    /* frame_2.bm intentionally omitted */
    mock_fs_add("/ext/dolphin/Missing2/frame_3.bm", NULL, 64);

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

    mock_fs_add("/ext/dolphin/Empty1/frame_0.bm", NULL, 32);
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

    mock_fs_add("/ext/dolphin/Oversized/frame_0.bm", NULL, 64);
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

    mock_fs_add("/ext/dolphin/ShortRead/frame_0.bm", NULL, 64);
    MockFile* f1 = mock_fs_add("/ext/dolphin/ShortRead/frame_1.bm", NULL, 64);
    f1->short_read = true;
    f1->short_read_len = 16;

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

static void benchmark_sad_song_63_frames(void) {
    mock_fs_reset();
    snprintf(ANIMATION_DIR, sizeof(ANIMATION_DIR), "/ext/dolphin");
    g_stats.simulate_fatfs_scan = true;

    const size_t num_frames = 63;
    char path[256];
    uint32_t order[63];
    for(size_t i = 0; i < num_frames; ++i) {
        snprintf(path, sizeof(path), "/ext/dolphin/L1_Sad_song_128x64/frame_%zu.bm", i);
        /* Typical compressed .bm frame size ~500 bytes */
        mock_fs_add(path, NULL, 480 + (i % 120));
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

int main(void) {
    test_valid_frames_and_exact_boundary();
    test_missing_frame_first_and_middle();
    test_empty_frame_rejected();
    test_oversized_frame_rejected();
    test_short_read_closes_and_cleans_up();
    benchmark_sad_song_63_frames();
    mock_fs_reset();
    printf("All animation_storage host tests passed.\n");
    return 0;
}
