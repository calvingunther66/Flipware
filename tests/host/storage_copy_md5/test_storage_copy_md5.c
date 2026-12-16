#include <furi.h>
#include <core/memmgr_heap.h>
#include <storage/storage.h>
#include <storage/storage_i.h>
#include <storage/storage_message.h>
#include <toolbox/stream/stream.h>
#include <toolbox/stream/file_stream.h>
#include <toolbox/dir_walk.h>
#include <toolbox/md5_calc.h>
#include <toolbox/crc32_calc.h>
#include <mbedtls/md5.h>

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_FILES    16
#define MAX_PATH_LEN 128

/* ---- Allocation size tracker ---- */

static size_t g_alloc_count_512 = 0;
static size_t g_alloc_count_4096 = 0;
static size_t g_alloc_max_size = 0;

static void reset_alloc_stats(void) {
    g_alloc_count_512 = 0;
    g_alloc_count_4096 = 0;
    g_alloc_max_size = 0;
}

void* host_tracked_malloc(size_t size) {
    if(size == 512) {
        g_alloc_count_512++;
    } else if(size == 4096) {
        g_alloc_count_4096++;
    }
    if(size > g_alloc_max_size) {
        g_alloc_max_size = size;
    }
    return calloc(1, size);
}

/* ---- Mock heap headroom ---- */

static size_t g_mock_max_free_block = 65536;

size_t memmgr_heap_get_max_free_block(void) {
    return g_mock_max_free_block;
}

/* ---- Minimal Furi / Storage runtime stubs ---- */

FuriThreadId furi_thread_get_current_id(void) {
    return (FuriThreadId)1;
}

FuriEventFlag* furi_event_flag_alloc(void) {
    return (FuriEventFlag*)1;
}

void furi_event_flag_free(FuriEventFlag* instance) {
    (void)instance;
}

uint32_t furi_event_flag_set(FuriEventFlag* instance, uint32_t flags) {
    (void)instance;
    return flags;
}

uint32_t furi_event_flag_wait(
    FuriEventFlag* instance,
    uint32_t flags,
    uint32_t options,
    uint32_t timeout) {
    (void)instance;
    (void)options;
    (void)timeout;
    return flags;
}

FuriPubSubSubscription*
    furi_pubsub_subscribe(FuriPubSub* pubsub, FuriPubSubCallback callback, void* callback_context) {
    (void)pubsub;
    (void)callback;
    (void)callback_context;
    return (FuriPubSubSubscription*)1;
}

void furi_pubsub_unsubscribe(FuriPubSub* pubsub, FuriPubSubSubscription* pubsub_subscription) {
    (void)pubsub;
    (void)pubsub_subscription;
}

bool file_info_is_dir(const FileInfo* file_info) {
    return (file_info->flags & FSF_DIRECTORY) != 0;
}

DirWalk* dir_walk_alloc(Storage* storage) {
    (void)storage;
    return NULL;
}

void dir_walk_free(DirWalk* dir_walk) {
    (void)dir_walk;
}

bool dir_walk_open(DirWalk* dir_walk, const char* path) {
    (void)dir_walk;
    (void)path;
    return false;
}

DirWalkResult dir_walk_read(DirWalk* dir_walk, FuriString* return_path, FileInfo* fileinfo) {
    (void)dir_walk;
    (void)return_path;
    (void)fileinfo;
    return DirWalkError;
}

FS_Error dir_walk_get_error(DirWalk* dir_walk) {
    (void)dir_walk;
    return FSE_NOT_IMPLEMENTED;
}

void* furi_record_open(const char* name) {
    (void)name;
    return NULL;
}

void furi_record_close(const char* name) {
    (void)name;
}

/* ---- In-memory filesystem + StorageSrv IPC dispatcher ---- */

typedef struct {
    bool used;
    char path[MAX_PATH_LEN];
    uint8_t* data;
    size_t size;
    size_t cap;
} MemFile;

typedef struct {
    bool open;
    MemFile* mem;
    size_t pos;
} OpenHandle;

typedef struct {
    size_t read_ipc_calls;
    size_t read_data_calls;
    size_t write_ipc_calls;
    size_t max_read_chunk;
    size_t max_write_chunk;
} IpcMetrics;

static Storage g_storage;
static MemFile g_files[MAX_FILES];
static OpenHandle g_handles[MAX_FILES * 2];
static IpcMetrics g_metrics;

static size_t g_fail_read_on_call = 0;
static FS_Error g_fail_read_error = FSE_OK;
static size_t g_fail_write_on_call = 0;
static FS_Error g_fail_write_error = FSE_OK;
static size_t g_short_read_on_call = 0;
static size_t g_short_read_limit = 0;

static void fs_reset_all(void) {
    for(size_t i = 0; i < MAX_FILES; i++) {
        free(g_files[i].data);
        memset(&g_files[i], 0, sizeof(g_files[i]));
    }
    memset(g_handles, 0, sizeof(g_handles));
    memset(&g_metrics, 0, sizeof(g_metrics));
    memset(&g_storage, 0, sizeof(g_storage));
    g_storage.message_queue = (FuriMessageQueue*)&g_storage;
    g_fail_read_on_call = 0;
    g_fail_read_error = FSE_OK;
    g_fail_write_on_call = 0;
    g_fail_write_error = FSE_OK;
    g_short_read_on_call = 0;
    g_short_read_limit = 0;
}

static void fs_reset_metrics(void) {
    memset(&g_metrics, 0, sizeof(g_metrics));
    g_fail_read_on_call = 0;
    g_fail_read_error = FSE_OK;
    g_fail_write_on_call = 0;
    g_fail_write_error = FSE_OK;
    g_short_read_on_call = 0;
    g_short_read_limit = 0;
}

static MemFile* fs_find(const char* path) {
    for(size_t i = 0; i < MAX_FILES; i++) {
        if(g_files[i].used && strcmp(g_files[i].path, path) == 0) {
            return &g_files[i];
        }
    }
    return NULL;
}

static MemFile* fs_create(const char* path) {
    for(size_t i = 0; i < MAX_FILES; i++) {
        if(!g_files[i].used) {
            g_files[i].used = true;
            strncpy(g_files[i].path, path, MAX_PATH_LEN - 1);
            g_files[i].path[MAX_PATH_LEN - 1] = '\0';
            g_files[i].data = NULL;
            g_files[i].size = 0;
            g_files[i].cap = 0;
            return &g_files[i];
        }
    }
    assert(0 && "mock fs full");
    return NULL;
}

static void fs_remove(const char* path) {
    MemFile* mf = fs_find(path);
    if(mf) {
        free(mf->data);
        memset(mf, 0, sizeof(*mf));
    }
}

static void fs_put_file(const char* path, const uint8_t* data, size_t size) {
    fs_remove(path);
    MemFile* mf = fs_create(path);
    if(size > 0) {
        mf->data = calloc(1, size);
        assert(mf->data != NULL);
        memcpy(mf->data, data, size);
        mf->size = size;
        mf->cap = size;
    }
}

static uint32_t handle_alloc(MemFile* mf) {
    for(uint32_t i = 1; i < COUNT_OF(g_handles); i++) {
        if(!g_handles[i].open) {
            g_handles[i].open = true;
            g_handles[i].mem = mf;
            g_handles[i].pos = 0;
            return i;
        }
    }
    assert(0 && "mock handle table full");
    return 0;
}

static OpenHandle* handle_get(File* file) {
    assert(file && file->file_id > 0 && file->file_id < COUNT_OF(g_handles));
    assert(g_handles[file->file_id].open);
    return &g_handles[file->file_id];
}

FuriStatus
    furi_message_queue_put(FuriMessageQueue* instance, const void* msg_ptr, uint32_t timeout) {
    (void)instance;
    (void)timeout;
    const StorageMessage* msg = (const StorageMessage*)msg_ptr;
    SAData* data = msg->data;
    SAReturn* ret = msg->return_data;

    switch(msg->command) {
    case StorageCommandFileOpen: {
        File* file = data->fopen.file;
        MemFile* mf = fs_find(data->fopen.path);
        if(data->fopen.open_mode == FSOM_OPEN_EXISTING) {
            if(!mf) {
                file->error_id = FSE_NOT_EXIST;
                ret->bool_value = false;
                break;
            }
        } else if(data->fopen.open_mode == FSOM_CREATE_NEW) {
            if(mf) {
                file->error_id = FSE_EXIST;
                ret->bool_value = false;
                break;
            }
            mf = fs_create(data->fopen.path);
        } else if(data->fopen.open_mode == FSOM_CREATE_ALWAYS) {
            if(!mf) mf = fs_create(data->fopen.path);
            mf->size = 0;
        } else {
            if(!mf) mf = fs_create(data->fopen.path);
        }
        file->file_id = handle_alloc(mf);
        file->error_id = FSE_OK;
        if(data->fopen.open_mode == FSOM_OPEN_APPEND) {
            g_handles[file->file_id].pos = mf->size;
        }
        ret->bool_value = true;
    } break;

    case StorageCommandFileClose: {
        File* file = data->file.file;
        if(file->file_id > 0 && file->file_id < COUNT_OF(g_handles)) {
            g_handles[file->file_id].open = false;
            g_handles[file->file_id].mem = NULL;
            g_handles[file->file_id].pos = 0;
            file->file_id = 0;
        }
        file->error_id = FSE_OK;
        ret->bool_value = true;
    } break;

    case StorageCommandFileRead: {
        File* file = data->fread.file;
        OpenHandle* h = handle_get(file);
        uint16_t to_read = data->fread.bytes_to_read;
        g_metrics.read_ipc_calls++;
        if(to_read > g_metrics.max_read_chunk) {
            g_metrics.max_read_chunk = to_read;
        }
        if(g_fail_read_on_call && g_metrics.read_ipc_calls == g_fail_read_on_call) {
            file->error_id = g_fail_read_error;
            ret->uint16_value = 0;
            break;
        }
        size_t avail = h->pos < h->mem->size ? h->mem->size - h->pos : 0;
        size_t actual = to_read < avail ? to_read : avail;
        if(g_short_read_on_call && g_metrics.read_ipc_calls == g_short_read_on_call &&
           actual > g_short_read_limit) {
            actual = g_short_read_limit;
        }
        if(actual > 0) {
            memcpy(data->fread.buff, h->mem->data + h->pos, actual);
            h->pos += actual;
            g_metrics.read_data_calls++;
        }
        file->error_id = FSE_OK;
        ret->uint16_value = (uint16_t)actual;
    } break;

    case StorageCommandFileWrite: {
        File* file = data->fwrite.file;
        OpenHandle* h = handle_get(file);
        uint16_t to_write = data->fwrite.bytes_to_write;
        g_metrics.write_ipc_calls++;
        if(to_write > g_metrics.max_write_chunk) {
            g_metrics.max_write_chunk = to_write;
        }
        if(g_fail_write_on_call && g_metrics.write_ipc_calls == g_fail_write_on_call) {
            file->error_id = g_fail_write_error;
            ret->uint16_value = 0;
            break;
        }
        size_t end = h->pos + to_write;
        if(end > h->mem->cap) {
            size_t new_cap = h->mem->cap ? h->mem->cap : 4096;
            while(new_cap < end) {
                new_cap *= 2;
            }
            uint8_t* grown = realloc(h->mem->data, new_cap);
            assert(grown != NULL);
            h->mem->data = grown;
            h->mem->cap = new_cap;
        }
        memcpy(h->mem->data + h->pos, data->fwrite.buff, to_write);
        h->pos += to_write;
        if(h->pos > h->mem->size) {
            h->mem->size = h->pos;
        }
        file->error_id = FSE_OK;
        ret->uint16_value = to_write;
    } break;

    case StorageCommandFileSeek: {
        File* file = data->fseek.file;
        OpenHandle* h = handle_get(file);
        size_t target = data->fseek.from_start ? data->fseek.offset : h->pos + data->fseek.offset;
        h->pos = target;
        file->error_id = FSE_OK;
        ret->bool_value = true;
    } break;

    case StorageCommandFileTell: {
        File* file = data->file.file;
        OpenHandle* h = handle_get(file);
        file->error_id = FSE_OK;
        ret->uint64_value = h->pos;
    } break;

    case StorageCommandFileSize: {
        File* file = data->file.file;
        OpenHandle* h = handle_get(file);
        file->error_id = FSE_OK;
        ret->uint64_value = h->mem->size;
    } break;

    case StorageCommandFileEof: {
        File* file = data->file.file;
        OpenHandle* h = handle_get(file);
        file->error_id = FSE_OK;
        ret->bool_value = h->pos >= h->mem->size;
    } break;

    case StorageCommandFileTruncate: {
        File* file = data->file.file;
        OpenHandle* h = handle_get(file);
        h->mem->size = h->pos;
        file->error_id = FSE_OK;
        ret->bool_value = true;
    } break;

    case StorageCommandCommonStat: {
        MemFile* mf = fs_find(data->cstat.path);
        if(!mf) {
            ret->error_value = FSE_NOT_EXIST;
        } else {
            if(data->cstat.fileinfo) {
                data->cstat.fileinfo->flags = 0;
                data->cstat.fileinfo->size = mf->size;
            }
            ret->error_value = FSE_OK;
        }
    } break;

    case StorageCommandCommonRemove: {
        MemFile* mf = fs_find(data->path.path);
        if(!mf) {
            ret->error_value = FSE_NOT_EXIST;
        } else {
            fs_remove(data->path.path);
            ret->error_value = FSE_OK;
        }
    } break;

    default:
        assert(0 && "unhandled StorageCommand in host test");
        break;
    }

    return FuriStatusOk;
}

/* ---- Helpers ---- */

static void fill_pattern(uint8_t* buf, size_t size, uint32_t seed) {
    uint32_t x = seed ? seed : 0x12345678u;
    for(size_t i = 0; i < size; i++) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        buf[i] = (uint8_t)(x & 0xFFu);
    }
}

static void compute_ref_md5(const uint8_t* data, size_t size, unsigned char out[16]) {
    mbedtls_md5_context ctx;
    mbedtls_md5_init(&ctx);
    mbedtls_md5_starts(&ctx);
    if(size > 0) {
        mbedtls_md5_update(&ctx, data, size);
    }
    mbedtls_md5_finish(&ctx, out);
    mbedtls_md5_free(&ctx);
}

static void md5_to_hex(const unsigned char digest[16], char hex[33]) {
    for(size_t i = 0; i < 16; i++) {
        snprintf(hex + i * 2, 3, "%02x", digest[i]);
    }
    hex[32] = '\0';
}

typedef struct {
    size_t count;
    uint8_t last_value;
    bool strictly_increasing;
} CrcProgressTracker;

static void crc_progress_tracker_cb(const uint8_t progress, void* context) {
    CrcProgressTracker* tracker = context;
    if(tracker->count > 0 && progress <= tracker->last_value) {
        tracker->strictly_increasing = false;
    }
    tracker->last_value = progress;
    tracker->count++;
}

/* ---- Test 1: 64 KiB benchmark & 8x IPC reduction ---- */

static void test_64k_benchmark_and_8x_reduction(void) {
    const size_t size_64k = 65536;
    uint8_t* payload = calloc(1, size_64k);
    assert(payload != NULL);
    fill_pattern(payload, size_64k, 0xA5A55A5Au);

    unsigned char ref_digest[16];
    char ref_hex[33];
    compute_ref_md5(payload, size_64k, ref_digest);
    md5_to_hex(ref_digest, ref_hex);

    fs_reset_all();
    fs_put_file("/ext/src64k.bin", payload, size_64k);

    /* --- 1a. stream_copy: 512B low-RAM baseline vs 4096B adaptive --- */
    g_mock_max_free_block = 5119;
    fs_reset_metrics();
    reset_alloc_stats();
    Stream* s_from = file_stream_alloc(&g_storage);
    Stream* s_to = file_stream_alloc(&g_storage);
    assert(file_stream_open(s_from, "/ext/src64k.bin", FSAM_READ, FSOM_OPEN_EXISTING));
    assert(file_stream_open(s_to, "/ext/dst_stream_512.bin", FSAM_WRITE, FSOM_CREATE_ALWAYS));
    reset_alloc_stats();
    assert(stream_copy(s_from, s_to, size_64k) == size_64k);
    size_t stream_512_r = g_metrics.read_ipc_calls;
    size_t stream_512_w = g_metrics.write_ipc_calls;
    assert(stream_512_r == 128);
    assert(stream_512_w == 128);
    assert(g_metrics.max_read_chunk == 512);
    assert(g_metrics.max_write_chunk == 512);
    assert(g_alloc_count_512 == 1 && g_alloc_count_4096 == 0);
    stream_free(s_from);
    stream_free(s_to);

    g_mock_max_free_block = 65536;
    fs_reset_metrics();
    s_from = file_stream_alloc(&g_storage);
    s_to = file_stream_alloc(&g_storage);
    assert(file_stream_open(s_from, "/ext/src64k.bin", FSAM_READ, FSOM_OPEN_EXISTING));
    assert(file_stream_open(s_to, "/ext/dst_stream_4k.bin", FSAM_WRITE, FSOM_CREATE_ALWAYS));
    reset_alloc_stats();
    assert(stream_copy(s_from, s_to, size_64k) == size_64k);
    size_t stream_4k_r = g_metrics.read_ipc_calls;
    size_t stream_4k_w = g_metrics.write_ipc_calls;
    assert(stream_4k_r == 16);
    assert(stream_4k_w == 16);
    assert(g_metrics.max_read_chunk == 4096);
    assert(g_metrics.max_write_chunk == 4096);
    assert(g_alloc_count_4096 == 1 && g_alloc_count_512 == 0);
    stream_free(s_from);
    stream_free(s_to);

    MemFile* mf_512 = fs_find("/ext/dst_stream_512.bin");
    MemFile* mf_4k = fs_find("/ext/dst_stream_4k.bin");
    assert(mf_512 && mf_512->size == size_64k && memcmp(mf_512->data, payload, size_64k) == 0);
    assert(mf_4k && mf_4k->size == size_64k && memcmp(mf_4k->data, payload, size_64k) == 0);

    /* --- 1b. storage_common_copy (routes through stream_copy_full) --- */
    fs_reset_metrics();
    g_mock_max_free_block = 65536;
    assert(storage_common_copy(&g_storage, "/ext/src64k.bin", "/ext/dst_common_4k.bin") == FSE_OK);
    assert(g_metrics.read_ipc_calls == 16);
    assert(g_metrics.write_ipc_calls == 16);
    MemFile* mf_common = fs_find("/ext/dst_common_4k.bin");
    assert(
        mf_common && mf_common->size == size_64k &&
        memcmp(mf_common->data, payload, size_64k) == 0);

    /* --- 1c. storage_file_copy_to_file: 512B baseline vs 4096B adaptive --- */
    g_mock_max_free_block = 5119;
    fs_reset_metrics();
    File* f_src = storage_file_alloc(&g_storage);
    File* f_dst = storage_file_alloc(&g_storage);
    assert(storage_file_open(f_src, "/ext/src64k.bin", FSAM_READ, FSOM_OPEN_EXISTING));
    assert(storage_file_open(f_dst, "/ext/dst_file_512.bin", FSAM_WRITE, FSOM_CREATE_ALWAYS));
    reset_alloc_stats();
    assert(storage_file_copy_to_file(f_src, f_dst, size_64k));
    size_t file_512_r = g_metrics.read_ipc_calls;
    size_t file_512_w = g_metrics.write_ipc_calls;
    assert(file_512_r == 128);
    assert(file_512_w == 128);
    assert(g_metrics.max_read_chunk == 512);
    assert(g_metrics.max_write_chunk == 512);
    assert(g_alloc_count_512 == 1 && g_alloc_count_4096 == 0);
    storage_file_free(f_src);
    storage_file_free(f_dst);

    g_mock_max_free_block = 65536;
    fs_reset_metrics();
    f_src = storage_file_alloc(&g_storage);
    f_dst = storage_file_alloc(&g_storage);
    assert(storage_file_open(f_src, "/ext/src64k.bin", FSAM_READ, FSOM_OPEN_EXISTING));
    assert(storage_file_open(f_dst, "/ext/dst_file_4k.bin", FSAM_WRITE, FSOM_CREATE_ALWAYS));
    reset_alloc_stats();
    assert(storage_file_copy_to_file(f_src, f_dst, size_64k));
    size_t file_4k_r = g_metrics.read_ipc_calls;
    size_t file_4k_w = g_metrics.write_ipc_calls;
    assert(file_4k_r == 16);
    assert(file_4k_w == 16);
    assert(g_metrics.max_read_chunk == 4096);
    assert(g_metrics.max_write_chunk == 4096);
    assert(g_alloc_count_4096 == 1 && g_alloc_count_512 == 0);
    storage_file_free(f_src);
    storage_file_free(f_dst);

    MemFile* mf_f512 = fs_find("/ext/dst_file_512.bin");
    MemFile* mf_f4k = fs_find("/ext/dst_file_4k.bin");
    assert(mf_f512 && mf_f512->size == size_64k && memcmp(mf_f512->data, payload, size_64k) == 0);
    assert(mf_f4k && mf_f4k->size == size_64k && memcmp(mf_f4k->data, payload, size_64k) == 0);

    /* --- 1d. md5_calc_file & md5_string_calc_file: 512B baseline vs 4096B adaptive --- */
    unsigned char digest_512[16];
    unsigned char digest_4k[16];
    FS_Error err = FSE_INTERNAL;

    g_mock_max_free_block = 5119;
    fs_reset_metrics();
    File* f_md5 = storage_file_alloc(&g_storage);
    reset_alloc_stats();
    assert(md5_calc_file(f_md5, "/ext/src64k.bin", digest_512, &err));
    assert(err == FSE_OK);
    size_t md5_512_data_r = g_metrics.read_data_calls;
    size_t md5_512_total_r = g_metrics.read_ipc_calls;
    assert(md5_512_data_r == 128);
    assert(md5_512_total_r == 129); /* 128 full reads + 1 EOF read */
    assert(g_metrics.max_read_chunk == 512);
    assert(g_alloc_count_512 == 1 && g_alloc_count_4096 == 0);
    assert(memcmp(digest_512, ref_digest, 16) == 0);

    g_mock_max_free_block = 65536;
    fs_reset_metrics();
    reset_alloc_stats();
    assert(md5_calc_file(f_md5, "/ext/src64k.bin", digest_4k, &err));
    assert(err == FSE_OK);
    size_t md5_4k_data_r = g_metrics.read_data_calls;
    size_t md5_4k_total_r = g_metrics.read_ipc_calls;
    assert(md5_4k_data_r == 16);
    assert(md5_4k_total_r == 17); /* 16 full reads + 1 EOF read */
    assert(g_metrics.max_read_chunk == 4096);
    assert(g_alloc_count_4096 == 1 && g_alloc_count_512 == 0);
    assert(memcmp(digest_4k, ref_digest, 16) == 0);

    FuriString* hex_out = furi_string_alloc();
    fs_reset_metrics();
    assert(md5_string_calc_file(f_md5, "/ext/src64k.bin", hex_out, &err));
    assert(err == FSE_OK);
    assert(strcmp(furi_string_get_cstr(hex_out), ref_hex) == 0);
    assert(g_metrics.read_data_calls == 16);
    furi_string_free(hex_out);
    storage_file_free(f_md5);

    /* --- 1e. crc32_calc_file: 512B baseline vs 4096B adaptive --- */
    uint32_t ref_crc = crc32_calc_buffer(0, payload, size_64k);
    File* f_crc = storage_file_alloc(&g_storage);
    assert(storage_file_open(f_crc, "/ext/src64k.bin", FSAM_READ, FSOM_OPEN_EXISTING));

    g_mock_max_free_block = 5119;
    fs_reset_metrics();
    reset_alloc_stats();
    CrcProgressTracker crc_prog_512 = {.strictly_increasing = true};
    uint32_t crc_512 = crc32_calc_file(f_crc, crc_progress_tracker_cb, &crc_prog_512);
    size_t crc_512_r = g_metrics.read_ipc_calls;
    assert(crc_512 == ref_crc);
    assert(crc_512_r == 128);
    assert(g_metrics.max_read_chunk == 512);
    assert(g_alloc_count_512 == 1 && g_alloc_count_4096 == 0);
    assert(crc_prog_512.strictly_increasing);
    assert(crc_prog_512.count <= 100 && crc_prog_512.last_value == 100);

    g_mock_max_free_block = 65536;
    fs_reset_metrics();
    reset_alloc_stats();
    CrcProgressTracker crc_prog_4k = {.strictly_increasing = true};
    uint32_t crc_4k = crc32_calc_file(f_crc, crc_progress_tracker_cb, &crc_prog_4k);
    size_t crc_4k_r = g_metrics.read_ipc_calls;
    assert(crc_4k == ref_crc);
    assert(crc_4k_r == 16);
    assert(g_metrics.max_read_chunk == 4096);
    assert(g_alloc_count_4096 == 1 && g_alloc_count_512 == 0);
    assert(crc_prog_4k.strictly_increasing);
    assert(crc_prog_4k.count == 16 && crc_prog_4k.last_value == 100);
    storage_file_free(f_crc);

    printf(
        "64 KiB stream_copy:               512B=(%zu R, %zu W) -> 4096B=(%zu R, %zu W) [%.1fx fewer calls]\n",
        stream_512_r,
        stream_512_w,
        stream_4k_r,
        stream_4k_w,
        (double)stream_512_r / (double)stream_4k_r);
    printf(
        "64 KiB storage_file_copy_to_file: 512B=(%zu R, %zu W) -> 4096B=(%zu R, %zu W) [%.1fx fewer calls]\n",
        file_512_r,
        file_512_w,
        file_4k_r,
        file_4k_w,
        (double)file_512_r / (double)file_4k_r);
    printf(
        "64 KiB md5_calc_file:             512B=(%zu data R, %zu total R) -> 4096B=(%zu data R, %zu total R) [%.1fx fewer data reads]\n",
        md5_512_data_r,
        md5_512_total_r,
        md5_4k_data_r,
        md5_4k_total_r,
        (double)md5_512_data_r / (double)md5_4k_data_r);
    printf(
        "64 KiB crc32_calc_file:           512B=(%zu R, %zu cb) -> 4096B=(%zu R, %zu cb) [%.1fx fewer reads]\n",
        crc_512_r,
        crc_prog_512.count,
        crc_4k_r,
        crc_prog_4k.count,
        (double)crc_512_r / (double)crc_4k_r);

    free(payload);
    printf("PASS test_64k_benchmark_and_8x_reduction\n");
}

/* ---- Test 2: Low-RAM fallback thresholds ---- */

static void test_low_ram_fallback_thresholds(void) {
    const size_t size = 8192;
    uint8_t* payload = calloc(1, size);
    assert(payload != NULL);
    fill_pattern(payload, size, 0x33445566u);

    unsigned char ref_digest[16];
    compute_ref_md5(payload, size, ref_digest);

    const size_t thresholds[] = {0, 1024, 4096, 5119, 5120, 5121, 16384};
    for(size_t i = 0; i < COUNT_OF(thresholds); i++) {
        size_t free_block = thresholds[i];
        bool expect_4k = free_block >= 5120;
        size_t expect_chunks = expect_4k ? 2 : 16;

        fs_reset_all();
        fs_put_file("/ext/in.bin", payload, size);
        g_mock_max_free_block = free_block;

        /* stream_copy */
        fs_reset_metrics();
        Stream* s_from = file_stream_alloc(&g_storage);
        Stream* s_to = file_stream_alloc(&g_storage);
        assert(file_stream_open(s_from, "/ext/in.bin", FSAM_READ, FSOM_OPEN_EXISTING));
        assert(file_stream_open(s_to, "/ext/out_s.bin", FSAM_WRITE, FSOM_CREATE_ALWAYS));
        reset_alloc_stats();
        assert(stream_copy(s_from, s_to, size) == size);
        assert(g_metrics.read_ipc_calls == expect_chunks);
        assert(g_metrics.write_ipc_calls == expect_chunks);
        assert(g_alloc_count_4096 == (expect_4k ? 1u : 0u));
        assert(g_alloc_count_512 == (expect_4k ? 0u : 1u));
        stream_free(s_from);
        stream_free(s_to);
        MemFile* mf = fs_find("/ext/out_s.bin");
        assert(mf && mf->size == size && memcmp(mf->data, payload, size) == 0);

        /* storage_file_copy_to_file */
        fs_reset_metrics();
        File* f_src = storage_file_alloc(&g_storage);
        File* f_dst = storage_file_alloc(&g_storage);
        assert(storage_file_open(f_src, "/ext/in.bin", FSAM_READ, FSOM_OPEN_EXISTING));
        assert(storage_file_open(f_dst, "/ext/out_f.bin", FSAM_WRITE, FSOM_CREATE_ALWAYS));
        reset_alloc_stats();
        assert(storage_file_copy_to_file(f_src, f_dst, size));
        assert(g_metrics.read_ipc_calls == expect_chunks);
        assert(g_metrics.write_ipc_calls == expect_chunks);
        assert(g_alloc_count_4096 == (expect_4k ? 1u : 0u));
        assert(g_alloc_count_512 == (expect_4k ? 0u : 1u));
        storage_file_free(f_src);
        storage_file_free(f_dst);
        mf = fs_find("/ext/out_f.bin");
        assert(mf && mf->size == size && memcmp(mf->data, payload, size) == 0);

        /* md5_calc_file */
        fs_reset_metrics();
        File* f_md5 = storage_file_alloc(&g_storage);
        unsigned char digest[16];
        FS_Error err = FSE_INTERNAL;
        reset_alloc_stats();
        assert(md5_calc_file(f_md5, "/ext/in.bin", digest, &err));
        assert(err == FSE_OK);
        assert(g_metrics.read_data_calls == expect_chunks);
        assert(g_alloc_count_4096 == (expect_4k ? 1u : 0u));
        assert(g_alloc_count_512 == (expect_4k ? 0u : 1u));
        assert(memcmp(digest, ref_digest, 16) == 0);
        storage_file_free(f_md5);

        /* crc32_calc_file */
        uint32_t ref_crc = crc32_calc_buffer(0, payload, size);
        fs_reset_metrics();
        File* f_crc = storage_file_alloc(&g_storage);
        assert(storage_file_open(f_crc, "/ext/in.bin", FSAM_READ, FSOM_OPEN_EXISTING));
        reset_alloc_stats();
        assert(crc32_calc_file(f_crc, NULL, NULL) == ref_crc);
        assert(g_metrics.read_ipc_calls == expect_chunks);
        assert(g_alloc_count_4096 == (expect_4k ? 1u : 0u));
        assert(g_alloc_count_512 == (expect_4k ? 0u : 1u));
        storage_file_free(f_crc);
    }

    free(payload);
    printf("PASS test_low_ram_fallback_thresholds\n");
}

/* ---- Test 3: Small-transfer allocation (size <= 512 allocates only 512B) ---- */

static void test_small_transfer_allocates_512b(void) {
    const size_t small_sizes[] = {0, 1, 17, 256, 511, 512};
    uint8_t payload[600];
    fill_pattern(payload, sizeof(payload), 0x778899AAu);

    g_mock_max_free_block = 65536;

    for(size_t i = 0; i < COUNT_OF(small_sizes); i++) {
        size_t sz = small_sizes[i];
        fs_reset_all();
        fs_put_file("/ext/small.bin", payload, sz);

        /* stream_copy */
        Stream* s_from = file_stream_alloc(&g_storage);
        Stream* s_to = file_stream_alloc(&g_storage);
        assert(file_stream_open(s_from, "/ext/small.bin", FSAM_READ, FSOM_OPEN_EXISTING));
        assert(file_stream_open(s_to, "/ext/small_s.bin", FSAM_WRITE, FSOM_CREATE_ALWAYS));
        fs_reset_metrics();
        reset_alloc_stats();
        assert(stream_copy(s_from, s_to, sz) == sz);
        assert(g_alloc_count_4096 == 0);
        assert(g_alloc_count_512 == 1);
        assert(g_alloc_max_size == 512);
        stream_free(s_from);
        stream_free(s_to);
        MemFile* mf = fs_find("/ext/small_s.bin");
        assert(mf && mf->size == sz && (sz == 0 || memcmp(mf->data, payload, sz) == 0));

        /* storage_file_copy_to_file */
        File* f_src = storage_file_alloc(&g_storage);
        File* f_dst = storage_file_alloc(&g_storage);
        assert(storage_file_open(f_src, "/ext/small.bin", FSAM_READ, FSOM_OPEN_EXISTING));
        assert(storage_file_open(f_dst, "/ext/small_f.bin", FSAM_WRITE, FSOM_CREATE_ALWAYS));
        fs_reset_metrics();
        reset_alloc_stats();
        assert(storage_file_copy_to_file(f_src, f_dst, sz));
        assert(g_alloc_count_4096 == 0);
        assert(g_alloc_count_512 == 1);
        assert(g_alloc_max_size == 512);
        storage_file_free(f_src);
        storage_file_free(f_dst);
        mf = fs_find("/ext/small_f.bin");
        assert(mf && mf->size == sz && (sz == 0 || memcmp(mf->data, payload, sz) == 0));

        /* crc32_calc_file */
        File* f_crc = storage_file_alloc(&g_storage);
        assert(storage_file_open(f_crc, "/ext/small.bin", FSAM_READ, FSOM_OPEN_EXISTING));
        fs_reset_metrics();
        reset_alloc_stats();
        CrcProgressTracker prog = {.strictly_increasing = true};
        uint32_t crc = crc32_calc_file(f_crc, crc_progress_tracker_cb, &prog);
        uint32_t expected_crc = (sz == 0) ? 0u : crc32_calc_buffer(0, payload, sz);
        assert(crc == expected_crc);
        assert(g_alloc_count_4096 == 0);
        if(sz == 0) {
            assert(g_alloc_count_512 == 0);
            assert(g_metrics.read_ipc_calls == 0);
            assert(prog.count == 0);
        } else {
            assert(g_alloc_count_512 == 1);
            assert(g_alloc_max_size == 512);
            assert(g_metrics.read_ipc_calls == 1);
            assert(prog.count == 1 && prog.last_value == 100);
        }
        storage_file_free(f_crc);
    }

    /* size == 513 with plenty of heap must upgrade to 4096B and finish in 1 read + 1 write */
    const size_t sz_513 = 513;
    fs_reset_all();
    fs_put_file("/ext/513.bin", payload, sz_513);

    Stream* s_from = file_stream_alloc(&g_storage);
    Stream* s_to = file_stream_alloc(&g_storage);
    assert(file_stream_open(s_from, "/ext/513.bin", FSAM_READ, FSOM_OPEN_EXISTING));
    assert(file_stream_open(s_to, "/ext/513_s.bin", FSAM_WRITE, FSOM_CREATE_ALWAYS));
    fs_reset_metrics();
    reset_alloc_stats();
    assert(stream_copy(s_from, s_to, sz_513) == sz_513);
    assert(g_alloc_count_4096 == 1 && g_alloc_count_512 == 0);
    assert(g_metrics.read_ipc_calls == 1 && g_metrics.write_ipc_calls == 1);
    stream_free(s_from);
    stream_free(s_to);

    File* f_src = storage_file_alloc(&g_storage);
    File* f_dst = storage_file_alloc(&g_storage);
    assert(storage_file_open(f_src, "/ext/513.bin", FSAM_READ, FSOM_OPEN_EXISTING));
    assert(storage_file_open(f_dst, "/ext/513_f.bin", FSAM_WRITE, FSOM_CREATE_ALWAYS));
    fs_reset_metrics();
    reset_alloc_stats();
    assert(storage_file_copy_to_file(f_src, f_dst, sz_513));
    assert(g_alloc_count_4096 == 1 && g_alloc_count_512 == 0);
    assert(g_metrics.read_ipc_calls == 1 && g_metrics.write_ipc_calls == 1);
    storage_file_free(f_src);
    storage_file_free(f_dst);

    File* f_crc = storage_file_alloc(&g_storage);
    assert(storage_file_open(f_crc, "/ext/513.bin", FSAM_READ, FSOM_OPEN_EXISTING));
    fs_reset_metrics();
    reset_alloc_stats();
    assert(crc32_calc_file(f_crc, NULL, NULL) == crc32_calc_buffer(0, payload, sz_513));
    assert(g_alloc_count_4096 == 1 && g_alloc_count_512 == 0);
    assert(g_metrics.read_ipc_calls == 1);
    storage_file_free(f_crc);

    printf("PASS test_small_transfer_allocates_512b\n");
}

/* ---- Test 4: Boundary sizes & cursor positions ---- */

static void test_boundary_sizes_and_cursors(void) {
    const size_t sizes[] = {0, 1, 511, 512, 513, 4095, 4096, 4097, 8192 + 333};
    const size_t max_sz = 8192 + 333;
    uint8_t* payload = calloc(1, max_sz);
    assert(payload != NULL);
    fill_pattern(payload, max_sz, 0xCAFEBABEu);

    for(size_t mode = 0; mode < 2; mode++) {
        g_mock_max_free_block = (mode == 0) ? 65536 : 4096;

        for(size_t i = 0; i < COUNT_OF(sizes); i++) {
            size_t sz = sizes[i];
            unsigned char ref_digest[16];
            compute_ref_md5(payload, sz, ref_digest);

            fs_reset_all();
            fs_put_file("/ext/b.bin", payload, sz);

            /* stream_copy_full */
            Stream* s_from = file_stream_alloc(&g_storage);
            Stream* s_to = file_stream_alloc(&g_storage);
            assert(file_stream_open(s_from, "/ext/b.bin", FSAM_READ, FSOM_OPEN_EXISTING));
            assert(file_stream_open(s_to, "/ext/b_full.bin", FSAM_WRITE, FSOM_CREATE_ALWAYS));
            assert(stream_copy_full(s_from, s_to) == sz);
            assert(stream_tell(s_from) == sz);
            assert(stream_tell(s_to) == sz);
            stream_free(s_from);
            stream_free(s_to);
            MemFile* mf = fs_find("/ext/b_full.bin");
            assert(mf && mf->size == sz && (sz == 0 || memcmp(mf->data, payload, sz) == 0));

            /* storage_file_copy_to_file */
            File* f_src = storage_file_alloc(&g_storage);
            File* f_dst = storage_file_alloc(&g_storage);
            assert(storage_file_open(f_src, "/ext/b.bin", FSAM_READ, FSOM_OPEN_EXISTING));
            assert(storage_file_open(f_dst, "/ext/b_copy.bin", FSAM_WRITE, FSOM_CREATE_ALWAYS));
            assert(storage_file_copy_to_file(f_src, f_dst, sz));
            assert(storage_file_tell(f_src) == sz);
            assert(storage_file_tell(f_dst) == sz);
            storage_file_free(f_src);
            storage_file_free(f_dst);
            mf = fs_find("/ext/b_copy.bin");
            assert(mf && mf->size == sz && (sz == 0 || memcmp(mf->data, payload, sz) == 0));

            /* md5_calc_file */
            File* f_md5 = storage_file_alloc(&g_storage);
            unsigned char digest[16];
            FS_Error err = FSE_INTERNAL;
            assert(md5_calc_file(f_md5, "/ext/b.bin", digest, &err));
            assert(err == FSE_OK);
            assert(memcmp(digest, ref_digest, 16) == 0);
            storage_file_free(f_md5);

            /* crc32_calc_file (both with and without progress_cb) */
            uint32_t ref_crc = (sz == 0) ? 0u : crc32_calc_buffer(0, payload, sz);
            File* f_crc = storage_file_alloc(&g_storage);
            assert(storage_file_open(f_crc, "/ext/b.bin", FSAM_READ, FSOM_OPEN_EXISTING));
            CrcProgressTracker prog = {.strictly_increasing = true};
            assert(crc32_calc_file(f_crc, crc_progress_tracker_cb, &prog) == ref_crc);
            assert(prog.strictly_increasing);
            if(sz == 0) {
                assert(prog.count == 0);
            } else {
                assert(prog.count >= 1 && prog.count <= 100);
                assert(prog.last_value == 100);
            }
            assert(crc32_calc_file(f_crc, NULL, NULL) == ref_crc);
            storage_file_free(f_crc);
        }

        /* Non-zero initial cursor position slice copy */
        const size_t offset = 137;
        const size_t slice_len = 5000;
        fs_reset_all();
        fs_put_file("/ext/slice.bin", payload, max_sz);

        Stream* s_from = file_stream_alloc(&g_storage);
        Stream* s_to = file_stream_alloc(&g_storage);
        assert(file_stream_open(s_from, "/ext/slice.bin", FSAM_READ, FSOM_OPEN_EXISTING));
        assert(file_stream_open(s_to, "/ext/slice_s.bin", FSAM_WRITE, FSOM_CREATE_ALWAYS));
        assert(stream_seek(s_from, (int32_t)offset, StreamOffsetFromStart));
        assert(stream_copy(s_from, s_to, slice_len) == slice_len);
        assert(stream_tell(s_from) == offset + slice_len);
        assert(stream_tell(s_to) == slice_len);
        stream_free(s_from);
        stream_free(s_to);
        MemFile* mf = fs_find("/ext/slice_s.bin");
        assert(mf && mf->size == slice_len && memcmp(mf->data, payload + offset, slice_len) == 0);

        File* f_src = storage_file_alloc(&g_storage);
        File* f_dst = storage_file_alloc(&g_storage);
        assert(storage_file_open(f_src, "/ext/slice.bin", FSAM_READ, FSOM_OPEN_EXISTING));
        assert(storage_file_open(f_dst, "/ext/slice_f.bin", FSAM_WRITE, FSOM_CREATE_ALWAYS));
        assert(storage_file_seek(f_src, (uint32_t)offset, true));
        assert(storage_file_copy_to_file(f_src, f_dst, slice_len));
        assert(storage_file_tell(f_src) == offset + slice_len);
        assert(storage_file_tell(f_dst) == slice_len);
        storage_file_free(f_src);
        storage_file_free(f_dst);
        mf = fs_find("/ext/slice_f.bin");
        assert(mf && mf->size == slice_len && memcmp(mf->data, payload + offset, slice_len) == 0);
    }

    free(payload);
    printf("PASS test_boundary_sizes_and_cursors\n");
}

/* ---- Test 5: Error propagation & partial transfers ---- */

static void test_error_and_partial_transfer_propagation(void) {
    const size_t size = 12288; /* 3 * 4096 */
    uint8_t* payload = calloc(1, size);
    assert(payload != NULL);
    fill_pattern(payload, size, 0xDEADBEEFu);

    g_mock_max_free_block = 65536;

    /* 5a. stream_copy read error on 2nd 4K chunk */
    fs_reset_all();
    fs_put_file("/ext/err.bin", payload, size);
    g_fail_read_on_call = 2;
    g_fail_read_error = FSE_INTERNAL;
    assert(storage_common_copy(&g_storage, "/ext/err.bin", "/ext/err_out.bin") == FSE_INTERNAL);

    /* 5b. stream_copy write error on 2nd 4K chunk */
    fs_reset_all();
    fs_put_file("/ext/err.bin", payload, size);
    g_fail_write_on_call = 2;
    g_fail_write_error = FSE_DENIED;
    assert(storage_common_copy(&g_storage, "/ext/err.bin", "/ext/err_out.bin") == FSE_DENIED);

    /* 5c. stream_copy partial transfer when requesting more than file size */
    fs_reset_all();
    fs_put_file("/ext/short.bin", payload, 5000);
    Stream* s_from = file_stream_alloc(&g_storage);
    Stream* s_to = file_stream_alloc(&g_storage);
    assert(file_stream_open(s_from, "/ext/short.bin", FSAM_READ, FSOM_OPEN_EXISTING));
    assert(file_stream_open(s_to, "/ext/short_out.bin", FSAM_WRITE, FSOM_CREATE_ALWAYS));
    /* First 4096 bytes succeed; second read gets 904 != 4096 and breaks, returning 4096 */
    assert(stream_copy(s_from, s_to, 8192) == 4096);
    stream_free(s_from);
    stream_free(s_to);

    /* 5d. storage_file_copy_to_file read error, write error, and EOF short read */
    fs_reset_all();
    fs_put_file("/ext/err.bin", payload, size);
    File* f_src = storage_file_alloc(&g_storage);
    File* f_dst = storage_file_alloc(&g_storage);
    assert(storage_file_open(f_src, "/ext/err.bin", FSAM_READ, FSOM_OPEN_EXISTING));
    assert(storage_file_open(f_dst, "/ext/err_f1.bin", FSAM_WRITE, FSOM_CREATE_ALWAYS));
    g_fail_read_on_call = 2;
    g_fail_read_error = FSE_INTERNAL;
    assert(!storage_file_copy_to_file(f_src, f_dst, size));
    assert(storage_file_get_error(f_src) == FSE_INTERNAL);
    storage_file_free(f_src);
    storage_file_free(f_dst);

    fs_reset_metrics();
    f_src = storage_file_alloc(&g_storage);
    f_dst = storage_file_alloc(&g_storage);
    assert(storage_file_open(f_src, "/ext/err.bin", FSAM_READ, FSOM_OPEN_EXISTING));
    assert(storage_file_open(f_dst, "/ext/err_f2.bin", FSAM_WRITE, FSOM_CREATE_ALWAYS));
    g_fail_write_on_call = 2;
    g_fail_write_error = FSE_DENIED;
    assert(!storage_file_copy_to_file(f_src, f_dst, size));
    assert(storage_file_get_error(f_dst) == FSE_DENIED);
    storage_file_free(f_src);
    storage_file_free(f_dst);

    /* 5e. md5_calc_file missing file, read error, and NULL file_error */
    fs_reset_all();
    fs_put_file("/ext/err.bin", payload, size);
    File* f_md5 = storage_file_alloc(&g_storage);
    unsigned char digest[16];
    FS_Error err = FSE_OK;
    assert(!md5_calc_file(f_md5, "/ext/does_not_exist.bin", digest, &err));
    assert(err == FSE_NOT_EXIST);
    assert(!md5_calc_file(f_md5, "/ext/does_not_exist.bin", digest, NULL));

    fs_reset_metrics();
    g_fail_read_on_call = 2;
    g_fail_read_error = FSE_INTERNAL;
    assert(!md5_calc_file(f_md5, "/ext/err.bin", digest, &err));
    assert(err == FSE_INTERNAL);
    storage_file_free(f_md5);

    /* 5f. crc32_calc_file short read and read error */
    fs_reset_all();
    fs_put_file("/ext/crc_short.bin", payload, size);
    File* f_crc = storage_file_alloc(&g_storage);
    assert(storage_file_open(f_crc, "/ext/crc_short.bin", FSAM_READ, FSOM_OPEN_EXISTING));
    fs_reset_metrics();
    g_short_read_on_call = 2;
    g_short_read_limit = 777;
    CrcProgressTracker short_prog = {.strictly_increasing = true};
    assert(
        crc32_calc_file(f_crc, crc_progress_tracker_cb, &short_prog) ==
        crc32_calc_buffer(0, payload, size));
    assert(short_prog.strictly_increasing && short_prog.last_value == 100);

    fs_reset_metrics();
    g_fail_read_on_call = 2;
    g_fail_read_error = FSE_INTERNAL;
    /* Only first 4,096 bytes are hashed before read error returns 0 bytes and breaks */
    assert(crc32_calc_file(f_crc, NULL, NULL) == crc32_calc_buffer(0, payload, 4096));
    assert(storage_file_get_error(f_crc) == FSE_INTERNAL);
    storage_file_free(f_crc);

    free(payload);
    printf("PASS test_error_and_partial_transfer_propagation\n");
}

/* ---- Test 6: Bounded progress_cb invocations on large file (512 KiB) ---- */

static void test_crc32_progress_cb_bounded(void) {
    const size_t size_512k = 512u * 1024u;
    uint8_t* payload = calloc(1, size_512k);
    assert(payload != NULL);
    fill_pattern(payload, size_512k, 0x11223344u);
    uint32_t ref_crc = crc32_calc_buffer(0, payload, size_512k);

    fs_reset_all();
    fs_put_file("/ext/big512k.bin", payload, size_512k);

    File* f_crc = storage_file_alloc(&g_storage);
    assert(storage_file_open(f_crc, "/ext/big512k.bin", FSAM_READ, FSOM_OPEN_EXISTING));

    /* Low-heap 512B mode: 1,024 reads, but progress_cb must fire at most 100 times */
    g_mock_max_free_block = 5119;
    fs_reset_metrics();
    CrcProgressTracker prog_512 = {.strictly_increasing = true};
    assert(crc32_calc_file(f_crc, crc_progress_tracker_cb, &prog_512) == ref_crc);
    assert(g_metrics.read_ipc_calls == 1024);
    assert(prog_512.strictly_increasing);
    assert(prog_512.count == 100 && prog_512.last_value == 100);

    /* High-heap 4096B mode: 128 reads, progress_cb still bounded <= 100 */
    g_mock_max_free_block = 65536;
    fs_reset_metrics();
    CrcProgressTracker prog_4k = {.strictly_increasing = true};
    assert(crc32_calc_file(f_crc, crc_progress_tracker_cb, &prog_4k) == ref_crc);
    assert(g_metrics.read_ipc_calls == 128);
    assert(prog_4k.strictly_increasing);
    assert(prog_4k.count == 100 && prog_4k.last_value == 100);

    storage_file_free(f_crc);
    free(payload);
    printf(
        "512 KiB crc32_calc_file progress_cb: 512B=(%zu reads -> %zu cb), 4096B=(%zu reads -> %zu cb)\n",
        (size_t)1024,
        prog_512.count,
        (size_t)128,
        prog_4k.count);
    printf("PASS test_crc32_progress_cb_bounded\n");
}

int main(void) {
    test_64k_benchmark_and_8x_reduction();
    test_low_ram_fallback_thresholds();
    test_small_transfer_allocates_512b();
    test_boundary_sizes_and_cursors();
    test_error_and_partial_transfer_propagation();
    test_crc32_progress_cb_bounded();
    return 0;
}
