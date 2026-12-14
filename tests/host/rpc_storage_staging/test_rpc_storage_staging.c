#include <furi.h>
#include <core/memmgr_heap.h>
#include <core/record.h>
#include <rpc/rpc.h>
#include <rpc/rpc_i.h>
#include <storage/storage.h>
#include <lib/toolbox/md5_calc.h>
#include <lib/toolbox/path.h>
#include <update_util/int_backup.h>
#include <toolbox/tar/tar_archive.h>

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_FILES     16
#define MAX_PATH_LEN  128
#define MAX_HANDLERS  32
#define SD_BLOCK_SIZE 512U

/* ---- Mock Storage with IPC + SD multi-block counters ---- */

typedef struct {
    bool used;
    char path[MAX_PATH_LEN];
    uint8_t* data;
    size_t size;
    size_t cap;
} MemFile;

typedef struct {
    size_t read_ipc_calls;
    size_t write_ipc_calls;
    size_t sd_cmd17_single_reads;
    size_t sd_cmd18_multi_reads;
    size_t sd_cmd24_single_writes;
    size_t sd_cmd25_multi_writes;
    size_t open_files_count;
} StorageMetrics;

struct Storage {
    MemFile files[MAX_FILES];
    StorageMetrics metrics;
    /* Error injection */
    size_t fail_write_on_call; /* 1-based call index, 0 = disabled */
    FS_Error fail_write_error;
    size_t fail_read_on_call; /* 1-based call index, 0 = disabled */
    FS_Error fail_read_error;
};

struct File {
    Storage* storage;
    MemFile* mem;
    size_t pos;
    bool open;
    FS_Error error;
};

static Storage g_storage;
static size_t g_mock_max_free_block = 65536;

size_t memmgr_heap_get_max_free_block(void) {
    return g_mock_max_free_block;
}

void* furi_record_open(const char* name) {
    assert(strcmp(name, RECORD_STORAGE) == 0);
    return &g_storage;
}

void furi_record_close(const char* name) {
    assert(strcmp(name, RECORD_STORAGE) == 0);
}

static void mock_storage_init(void) {
    memset(&g_storage, 0, sizeof(g_storage));
}

static void mock_storage_free_all(void) {
    for(size_t i = 0; i < MAX_FILES; i++) {
        free(g_storage.files[i].data);
        g_storage.files[i].data = NULL;
        g_storage.files[i].used = false;
        g_storage.files[i].size = 0;
        g_storage.files[i].cap = 0;
    }
    assert(g_storage.metrics.open_files_count == 0);
}

static void mock_storage_reset_metrics(void) {
    size_t open_cnt = g_storage.metrics.open_files_count;
    memset(&g_storage.metrics, 0, sizeof(g_storage.metrics));
    g_storage.metrics.open_files_count = open_cnt;
    g_storage.fail_write_on_call = 0;
    g_storage.fail_write_error = FSE_OK;
    g_storage.fail_read_on_call = 0;
    g_storage.fail_read_error = FSE_OK;
}

static MemFile* mock_storage_find(Storage* s, const char* path) {
    for(size_t i = 0; i < MAX_FILES; i++) {
        if(s->files[i].used && strcmp(s->files[i].path, path) == 0) {
            return &s->files[i];
        }
    }
    return NULL;
}

static MemFile* mock_storage_create(Storage* s, const char* path) {
    for(size_t i = 0; i < MAX_FILES; i++) {
        if(!s->files[i].used) {
            s->files[i].used = true;
            strncpy(s->files[i].path, path, MAX_PATH_LEN - 1);
            s->files[i].path[MAX_PATH_LEN - 1] = '\0';
            s->files[i].data = NULL;
            s->files[i].size = 0;
            s->files[i].cap = 0;
            return &s->files[i];
        }
    }
    assert(0 && "mock storage full");
    return NULL;
}

File* storage_file_alloc(Storage* storage) {
    File* file = calloc(1, sizeof(File));
    file->storage = storage;
    return file;
}

void storage_file_free(File* file) {
    if(file->open) {
        storage_file_close(file);
    }
    free(file);
}

bool storage_file_open(
    File* file,
    const char* path,
    FS_AccessMode access_mode,
    FS_OpenMode open_mode) {
    (void)access_mode;
    MemFile* mf = mock_storage_find(file->storage, path);
    if(open_mode == FSOM_OPEN_EXISTING) {
        if(!mf) {
            file->error = FSE_NOT_EXIST;
            return false;
        }
    } else if(open_mode == FSOM_CREATE_ALWAYS) {
        if(!mf) mf = mock_storage_create(file->storage, path);
        mf->size = 0;
    } else {
        if(!mf) mf = mock_storage_create(file->storage, path);
    }
    file->mem = mf;
    file->pos = 0;
    file->open = true;
    file->error = FSE_OK;
    file->storage->metrics.open_files_count++;
    return true;
}

bool storage_file_close(File* file) {
    if(file->open) {
        file->open = false;
        file->mem = NULL;
        file->pos = 0;
        assert(file->storage->metrics.open_files_count > 0);
        file->storage->metrics.open_files_count--;
    }
    return true;
}

FS_Error storage_file_get_error(File* file) {
    return file->error;
}

uint64_t storage_file_size(File* file) {
    assert(file->open && file->mem);
    return file->mem->size;
}

size_t storage_file_read(File* file, void* buff, size_t bytes_to_read) {
    assert(file->open && file->mem);
    if(bytes_to_read == 0) return 0;

    file->storage->metrics.read_ipc_calls++;
    if(file->storage->fail_read_on_call &&
       file->storage->metrics.read_ipc_calls == file->storage->fail_read_on_call) {
        file->error = file->storage->fail_read_error;
        return 0;
    }

    /* Model FatFS -> furi_hal_sd.c:760 multi-block threshold (blocks > 1 => CMD18) */
    size_t full_blocks = bytes_to_read / SD_BLOCK_SIZE;
    if(full_blocks > 1) {
        file->storage->metrics.sd_cmd18_multi_reads++;
    } else {
        file->storage->metrics.sd_cmd17_single_reads++;
    }

    size_t avail = (file->pos < file->mem->size) ? (file->mem->size - file->pos) : 0;
    size_t n = (bytes_to_read < avail) ? bytes_to_read : avail;
    if(n > 0) {
        memcpy(buff, file->mem->data + file->pos, n);
        file->pos += n;
    }
    return n;
}

size_t storage_file_write(File* file, const void* buff, size_t bytes_to_write) {
    assert(file->open && file->mem);
    if(bytes_to_write == 0) return 0;

    file->storage->metrics.write_ipc_calls++;
    if(file->storage->fail_write_on_call &&
       file->storage->metrics.write_ipc_calls == file->storage->fail_write_on_call) {
        file->error = file->storage->fail_write_error;
        return 0;
    }

    /* Model FatFS -> furi_hal_sd.c:800 multi-block threshold (blocks > 1 => CMD25) */
    size_t full_blocks = bytes_to_write / SD_BLOCK_SIZE;
    if(full_blocks > 1) {
        file->storage->metrics.sd_cmd25_multi_writes++;
    } else {
        file->storage->metrics.sd_cmd24_single_writes++;
    }

    size_t needed = file->pos + bytes_to_write;
    if(needed > file->mem->cap) {
        size_t new_cap = file->mem->cap ? file->mem->cap : 4096;
        while(new_cap < needed) {
            new_cap *= 2;
        }
        file->mem->data = realloc(file->mem->data, new_cap);
        assert(file->mem->data != NULL);
        file->mem->cap = new_cap;
    }
    memcpy(file->mem->data + file->pos, buff, bytes_to_write);
    file->pos += bytes_to_write;
    if(file->pos > file->mem->size) {
        file->mem->size = file->pos;
    }
    return bytes_to_write;
}

/* Unused storage stubs required to link rpc_storage.c */
bool storage_dir_open(File* file, const char* path) {
    (void)file;
    (void)path;
    return false;
}
bool storage_dir_close(File* file) {
    (void)file;
    return true;
}
bool storage_dir_read(File* file, FileInfo* fileinfo, char* name, uint16_t name_length) {
    (void)file;
    (void)fileinfo;
    (void)name;
    (void)name_length;
    return false;
}
FS_Error storage_common_fs_info(
    Storage* storage,
    const char* fs_path,
    uint64_t* total_space,
    uint64_t* free_space) {
    (void)storage;
    (void)fs_path;
    *total_space = 0;
    *free_space = 0;
    return FSE_OK;
}
FS_Error storage_common_timestamp(Storage* storage, const char* path, uint32_t* timestamp) {
    (void)storage;
    (void)path;
    *timestamp = 0;
    return FSE_OK;
}
FS_Error storage_common_stat(Storage* storage, const char* path, FileInfo* fileinfo) {
    MemFile* mf = mock_storage_find(storage, path);
    if(!mf) return FSE_NOT_EXIST;
    fileinfo->flags = 0;
    fileinfo->size = mf->size;
    return FSE_OK;
}
FS_Error storage_common_remove(Storage* storage, const char* path) {
    (void)storage;
    (void)path;
    return FSE_OK;
}
FS_Error storage_common_mkdir(Storage* storage, const char* path) {
    (void)storage;
    (void)path;
    return FSE_OK;
}
FS_Error storage_common_rename(Storage* storage, const char* old_path, const char* new_path) {
    (void)storage;
    (void)old_path;
    (void)new_path;
    return FSE_OK;
}
bool storage_simply_remove_recursive(Storage* storage, const char* path) {
    (void)storage;
    (void)path;
    return true;
}
bool md5_string_calc_file(File* file, const char* path, FuriString* output, FS_Error* file_error) {
    (void)file;
    (void)path;
    (void)output;
    if(file_error) *file_error = FSE_OK;
    return true;
}
bool path_contains_only_ascii(const char* path) {
    if(!path || path[0] == '\0') return false;
    for(const unsigned char* p = (const unsigned char*)path; *p; ++p) {
        if(*p > 0x7F) return false;
    }
    return true;
}
bool int_backup_create(Storage* storage, const char* archive_path) {
    (void)storage;
    (void)archive_path;
    return true;
}
bool int_backup_unpack(Storage* storage, const char* archive_path) {
    (void)storage;
    (void)archive_path;
    return true;
}
TarArchive* tar_archive_alloc(Storage* storage) {
    (void)storage;
    return NULL;
}
void tar_archive_free(TarArchive* archive) {
    (void)archive;
}
TarOpenMode tar_archive_get_mode_for_path(const char* path) {
    (void)path;
    return 0;
}
bool tar_archive_open(TarArchive* archive, const char* path, TarOpenMode mode) {
    (void)archive;
    (void)path;
    (void)mode;
    return false;
}
bool tar_archive_unpack_to(TarArchive* archive, const char* destination, void* cb) {
    (void)archive;
    (void)destination;
    (void)cb;
    return false;
}

/* ---- Mock RPC session & nanopb ---- */

const pb_msgdesc_t PB_Main_msg = {0};

void pb_release(const pb_msgdesc_t* fields, void* dest_struct) {
    (void)fields;
    PB_Main* msg = dest_struct;
    if(msg->which_content == PB_Main_storage_read_response_tag) {
        free(msg->content.storage_read_response.file.data);
        msg->content.storage_read_response.file.data = NULL;
    } else if(msg->which_content == PB_Main_storage_list_response_tag) {
        for(pb_size_t i = 0; i < msg->content.storage_list_response.file_count; ++i) {
            free(msg->content.storage_list_response.file[i].name);
            msg->content.storage_list_response.file[i].name = NULL;
        }
    }
}

typedef struct {
    uint32_t command_id;
    PB_CommandStatus status;
    bool has_next;
    pb_size_t which_content;
    size_t data_size;
} RecordedResponse;

struct RpcSession {
    pb_size_t tags[MAX_HANDLERS];
    RpcHandler handlers[MAX_HANDLERS];
    size_t handler_count;

    /* Captured output stream for read verification */
    uint8_t* read_accum;
    size_t read_accum_len;
    size_t read_accum_cap;
    size_t read_frame_count;
    size_t read_max_frame_size;
    void* first_read_data_ptr;
    size_t unique_read_data_ptrs;

    /* Last non-read (or final) response */
    RecordedResponse responses[16];
    size_t response_count;
};

static void mock_session_reset_capture(RpcSession* s) {
    s->read_accum_len = 0;
    s->read_frame_count = 0;
    s->read_max_frame_size = 0;
    s->first_read_data_ptr = NULL;
    s->unique_read_data_ptrs = 0;
    s->response_count = 0;
}

static void mock_session_free(RpcSession* s) {
    free(s->read_accum);
    s->read_accum = NULL;
    s->read_accum_cap = 0;
}

void rpc_add_handler(RpcSession* session, pb_size_t message_tag, RpcHandler* handler) {
    assert(session->handler_count < MAX_HANDLERS);
    session->tags[session->handler_count] = message_tag;
    session->handlers[session->handler_count] = *handler;
    session->handler_count++;
}

static void mock_dispatch(RpcSession* session, const PB_Main* req) {
    for(size_t i = 0; i < session->handler_count; ++i) {
        if(session->tags[i] == req->which_content) {
            session->handlers[i].message_handler(req, session->handlers[i].context);
            return;
        }
    }
    assert(0 && "unhandled rpc tag");
}

void rpc_send(RpcSession* session, PB_Main* message) {
    if(message->which_content == PB_Main_storage_read_response_tag) {
        assert(message->content.storage_read_response.has_file);
        assert(message->content.storage_read_response.file.data != NULL);
        size_t sz = message->content.storage_read_response.file.data->size;
        assert(sz <= 512);
        if(sz > session->read_max_frame_size) {
            session->read_max_frame_size = sz;
        }
        if(session->read_frame_count == 0) {
            session->first_read_data_ptr = message->content.storage_read_response.file.data;
            session->unique_read_data_ptrs = 1;
        } else if(message->content.storage_read_response.file.data != session->first_read_data_ptr) {
            session->unique_read_data_ptrs++;
        }
        session->read_frame_count++;

        if(session->read_accum_len + sz > session->read_accum_cap) {
            size_t nc = session->read_accum_cap ? session->read_accum_cap : 4096;
            while(nc < session->read_accum_len + sz)
                nc *= 2;
            session->read_accum = realloc(session->read_accum, nc);
            assert(session->read_accum != NULL);
            session->read_accum_cap = nc;
        }
        if(sz > 0) {
            memcpy(
                session->read_accum + session->read_accum_len,
                message->content.storage_read_response.file.data->bytes,
                sz);
            session->read_accum_len += sz;
        }
        if(!message->has_next && session->response_count < 16) {
            session->responses[session->response_count++] = (RecordedResponse){
                .command_id = message->command_id,
                .status = message->command_status,
                .has_next = message->has_next,
                .which_content = message->which_content,
                .data_size = sz,
            };
        }
    } else if(session->response_count < 16) {
        session->responses[session->response_count++] = (RecordedResponse){
            .command_id = message->command_id,
            .status = message->command_status,
            .has_next = message->has_next,
            .which_content = message->which_content,
            .data_size = 0,
        };
    }
}

void rpc_send_and_release(RpcSession* session, PB_Main* message) {
    rpc_send(session, message);
    pb_release(&PB_Main_msg, message);
}

void rpc_send_and_release_empty(RpcSession* session, uint32_t command_id, PB_CommandStatus status) {
    PB_Main message = {
        .command_id = command_id,
        .command_status = status,
        .has_next = false,
        .which_content = PB_Main_empty_tag,
    };
    rpc_send_and_release(session, &message);
}

/* ---- Helpers ---- */

static uint8_t pattern_byte(size_t i) {
    return (uint8_t)((i * 131U + 29U) ^ (i >> 8));
}

static uint64_t fnv1a_hash(const uint8_t* data, size_t len) {
    uint64_t h = 14695981039346656037ULL;
    for(size_t i = 0; i < len; ++i) {
        h ^= data[i];
        h *= 1099511628211ULL;
    }
    return h;
}

static void rpc_write_file(
    RpcSession* session,
    uint32_t cmd_id,
    const char* path,
    const uint8_t* data,
    size_t total_size,
    size_t chunk_size,
    bool trailing_empty_packet) {
    size_t offset = 0;
    do {
        size_t n = total_size - offset;
        if(n > chunk_size) n = chunk_size;
        pb_bytes_array_t* arr = malloc(PB_BYTES_ARRAY_T_ALLOCSIZE(n));
        arr->size = (pb_size_t)n;
        if(n > 0) memcpy(arr->bytes, data + offset, n);

        offset += n;
        bool has_next = (offset < total_size) || trailing_empty_packet;

        PB_Main req = {0};
        req.command_id = cmd_id;
        req.which_content = PB_Main_storage_write_request_tag;
        req.has_next = has_next;
        req.content.storage_write_request.path = (char*)path;
        req.content.storage_write_request.has_file = true;
        req.content.storage_write_request.file.data = arr;

        mock_dispatch(session, &req);
        free(arr);
    } while(offset < total_size);

    if(trailing_empty_packet) {
        PB_Main req = {0};
        req.command_id = cmd_id;
        req.which_content = PB_Main_storage_write_request_tag;
        req.has_next = false;
        req.content.storage_write_request.path = (char*)path;
        req.content.storage_write_request.has_file = false;
        mock_dispatch(session, &req);
    }
}

static void rpc_read_file(RpcSession* session, uint32_t cmd_id, const char* path) {
    PB_Main req = {0};
    req.command_id = cmd_id;
    req.which_content = PB_Main_storage_read_request_tag;
    req.content.storage_read_request.path = (char*)path;
    mock_dispatch(session, &req);
}

/* ---- Tests ---- */

static void test_boundary_sizes_and_paths(void) {
    RpcSession session = {0};
    void* ctx = rpc_system_storage_alloc(&session);

    const size_t sizes[] = {0, 1, 512, 513, 4096, 4097, 65536};
    const char* paths[] = {"/ext/test_file.bin", "/int/test_file.bin"};
    uint32_t cmd_id = 1;

    for(size_t p = 0; p < sizeof(paths) / sizeof(paths[0]); ++p) {
        for(size_t s = 0; s < sizeof(sizes) / sizeof(sizes[0]); ++s) {
            size_t sz = sizes[s];
            uint8_t* src = sz ? malloc(sz) : NULL;
            for(size_t i = 0; i < sz; ++i)
                src[i] = pattern_byte(i + p * 7);

            mock_session_reset_capture(&session);
            rpc_write_file(&session, ++cmd_id, paths[p], src, sz, 512, false);
            assert(session.response_count == 1);
            assert(session.responses[0].command_id == cmd_id);
            assert(session.responses[0].status == PB_CommandStatus_OK);
            assert(g_storage.metrics.open_files_count == 0);

            mock_session_reset_capture(&session);
            rpc_read_file(&session, ++cmd_id, paths[p]);
            assert(session.read_accum_len == sz);
            if(sz > 0) {
                assert(memcmp(session.read_accum, src, sz) == 0);
                assert(fnv1a_hash(session.read_accum, sz) == fnv1a_hash(src, sz));
            }
            assert(session.read_max_frame_size <= 512);
            /* Reusable PB_BYTES_ARRAY_T buffer across all frames */
            assert(session.unique_read_data_ptrs == 1);
            assert(g_storage.metrics.open_files_count == 0);

            free(src);
        }
    }

    rpc_system_storage_free(ctx);
    mock_session_free(&session);
    printf("PASS test_boundary_sizes_and_paths\n");
}

static void test_non_512_chunks_and_trailing_empty(void) {
    RpcSession session = {0};
    void* ctx = rpc_system_storage_alloc(&session);

    const size_t chunk_sizes[] = {300, 1000, 5000};
    const size_t total_size = 10000;
    uint8_t* src = malloc(total_size);
    for(size_t i = 0; i < total_size; ++i)
        src[i] = pattern_byte(i);

    uint32_t cmd_id = 100;
    for(size_t c = 0; c < sizeof(chunk_sizes) / sizeof(chunk_sizes[0]); ++c) {
        mock_storage_reset_metrics();
        mock_session_reset_capture(&session);
        rpc_write_file(
            &session, ++cmd_id, "/ext/unaligned.bin", src, total_size, chunk_sizes[c], true);
        assert(session.response_count == 1);
        assert(session.responses[0].status == PB_CommandStatus_OK);
        /* 10,000 bytes -> 2 full 4096-byte flushes + 1 final 1808-byte flush = 3 IPC calls */
        assert(g_storage.metrics.write_ipc_calls == 3);
        assert(g_storage.metrics.sd_cmd25_multi_writes == 3);

        mock_session_reset_capture(&session);
        rpc_read_file(&session, ++cmd_id, "/ext/unaligned.bin");
        assert(session.read_accum_len == total_size);
        assert(memcmp(session.read_accum, src, total_size) == 0);
    }

    free(src);
    rpc_system_storage_free(ctx);
    mock_session_free(&session);
    printf("PASS test_non_512_chunks_and_trailing_empty\n");
}

static void test_1mb_batching_and_benchmark(void) {
    const size_t one_mb = 1024U * 1024U;
    uint8_t* src = malloc(one_mb);
    for(size_t i = 0; i < one_mb; ++i)
        src[i] = pattern_byte(i);

    RpcSession session = {0};
    void* ctx = rpc_system_storage_alloc(&session);

    /* 1. Buffered (4,096-byte staging) 1 MB write + read */
    g_mock_max_free_block = 65536;
    mock_storage_reset_metrics();
    rpc_system_storage_reset_stats();
    mock_session_reset_capture(&session);

    rpc_write_file(&session, 1, "/ext/1mb.bin", src, one_mb, 512, false);
    assert(session.response_count == 1);
    assert(session.responses[0].status == PB_CommandStatus_OK);
    StorageMetrics staged_write = g_storage.metrics;

    mock_storage_reset_metrics();
    mock_session_reset_capture(&session);
    rpc_read_file(&session, 2, "/ext/1mb.bin");
    StorageMetrics staged_read = g_storage.metrics;

    assert(session.read_accum_len == one_mb);
    assert(memcmp(session.read_accum, src, one_mb) == 0);
    assert(session.read_frame_count == 2048);
    assert(session.read_max_frame_size == 512);
    assert(session.unique_read_data_ptrs == 1);

    RpcStorageStats stats = {0};
    rpc_system_storage_get_stats(&stats);
    assert(stats.write_calls == 256);
    assert(stats.read_calls == 256);
    assert(stats.write_bytes == one_mb);
    assert(stats.read_bytes == one_mb);

    assert(staged_write.write_ipc_calls == 256);
    assert(staged_write.sd_cmd25_multi_writes == 256);
    assert(staged_write.sd_cmd24_single_writes == 0);

    assert(staged_read.read_ipc_calls == 256);
    assert(staged_read.sd_cmd18_multi_reads == 256);
    assert(staged_read.sd_cmd17_single_reads == 0);

    /* 2. Unbuffered fallback (simulating low heap) 1 MB write + read */
    g_mock_max_free_block = 2048;
    mock_storage_reset_metrics();
    mock_session_reset_capture(&session);
    rpc_write_file(&session, 3, "/ext/1mb_fallback.bin", src, one_mb, 512, false);
    assert(session.response_count == 1);
    assert(session.responses[0].status == PB_CommandStatus_OK);
    StorageMetrics unbuf_write = g_storage.metrics;

    mock_storage_reset_metrics();
    mock_session_reset_capture(&session);
    rpc_read_file(&session, 4, "/ext/1mb_fallback.bin");
    StorageMetrics unbuf_read = g_storage.metrics;

    assert(session.read_accum_len == one_mb);
    assert(memcmp(session.read_accum, src, one_mb) == 0);
    assert(unbuf_write.write_ipc_calls == 2048);
    assert(unbuf_write.sd_cmd24_single_writes == 2048);
    assert(unbuf_write.sd_cmd25_multi_writes == 0);
    assert(unbuf_read.read_ipc_calls == 2048);
    assert(unbuf_read.sd_cmd17_single_reads == 2048);
    assert(unbuf_read.sd_cmd18_multi_reads == 0);

    g_mock_max_free_block = 65536;

    printf(
        "1 MB RPC Write: unbuffered=(%zu IPC, %zu CMD24, %zu CMD25) -> staged=(%zu IPC, %zu CMD24, %zu CMD25) [8.0x fewer calls]\n",
        unbuf_write.write_ipc_calls,
        unbuf_write.sd_cmd24_single_writes,
        unbuf_write.sd_cmd25_multi_writes,
        staged_write.write_ipc_calls,
        staged_write.sd_cmd24_single_writes,
        staged_write.sd_cmd25_multi_writes);
    printf(
        "1 MB RPC Read:  unbuffered=(%zu IPC, %zu CMD17, %zu CMD18) -> staged=(%zu IPC, %zu CMD17, %zu CMD18) [8.0x fewer calls]\n",
        unbuf_read.read_ipc_calls,
        unbuf_read.sd_cmd17_single_reads,
        unbuf_read.sd_cmd18_multi_reads,
        staged_read.read_ipc_calls,
        staged_read.sd_cmd17_single_reads,
        staged_read.sd_cmd18_multi_reads);

    free(src);
    rpc_system_storage_free(ctx);
    mock_session_free(&session);
    printf("PASS test_1mb_batching_and_benchmark\n");
}

static void test_interrupted_writes_and_teardown(void) {
    RpcSession session = {0};
    void* ctx = rpc_system_storage_alloc(&session);

    pb_bytes_array_t* chunk = malloc(PB_BYTES_ARRAY_T_ALLOCSIZE(512));
    chunk->size = 512;
    memset(chunk->bytes, 0x5A, 512);

    /* Case 1: Interrupt with new write command_id */
    mock_session_reset_capture(&session);
    PB_Main w1 = {
        .command_id = 10,
        .which_content = PB_Main_storage_write_request_tag,
        .has_next = true,
        .content.storage_write_request =
            {
                .path = "/ext/int1.bin",
                .has_file = true,
                .file.data = chunk,
            },
    };
    mock_dispatch(&session, &w1);
    assert(g_storage.metrics.open_files_count == 1);

    PB_Main w2 = {
        .command_id = 11,
        .which_content = PB_Main_storage_write_request_tag,
        .has_next = false,
        .content.storage_write_request =
            {
                .path = "/ext/int2.bin",
                .has_file = true,
                .file.data = chunk,
            },
    };
    mock_dispatch(&session, &w2);
    assert(session.response_count == 2);
    assert(session.responses[0].command_id == 10);
    assert(session.responses[0].status == PB_CommandStatus_ERROR_CONTINUOUS_COMMAND_INTERRUPTED);
    assert(session.responses[1].command_id == 11);
    assert(session.responses[1].status == PB_CommandStatus_OK);
    assert(g_storage.metrics.open_files_count == 0);

    /* Case 2: Interrupt with non-write command (stat) */
    mock_session_reset_capture(&session);
    w1.command_id = 12;
    mock_dispatch(&session, &w1);
    assert(g_storage.metrics.open_files_count == 1);

    PB_Main stat_req = {
        .command_id = 13,
        .which_content = PB_Main_storage_stat_request_tag,
        .content.storage_stat_request.path = "/ext/int2.bin",
    };
    mock_dispatch(&session, &stat_req);
    assert(session.response_count == 2);
    assert(session.responses[0].command_id == 12);
    assert(session.responses[0].status == PB_CommandStatus_ERROR_CONTINUOUS_COMMAND_INTERRUPTED);
    assert(session.responses[1].command_id == 13);
    assert(session.responses[1].status == PB_CommandStatus_OK);
    assert(g_storage.metrics.open_files_count == 0);

    /* Case 3: Session teardown mid-write (LeakSanitizer verifies 0 leaked bytes) */
    w1.command_id = 14;
    mock_dispatch(&session, &w1);
    assert(g_storage.metrics.open_files_count == 1);

    free(chunk);
    rpc_system_storage_free(ctx);
    assert(g_storage.metrics.open_files_count == 0);
    mock_session_free(&session);
    printf("PASS test_interrupted_writes_and_teardown\n");
}

static void test_storage_errors(void) {
    RpcSession session = {0};
    void* ctx = rpc_system_storage_alloc(&session);

    uint8_t* data = malloc(8192);
    for(size_t i = 0; i < 8192; ++i)
        data[i] = (uint8_t)(i & 0xFF);

    /* Case 1: Write failure during final staging flush (!has_next) */
    mock_storage_reset_metrics();
    g_storage.fail_write_on_call = 1; /* 1024-byte write only flushes on !has_next */
    g_storage.fail_write_error = FSE_DENIED;
    mock_session_reset_capture(&session);

    rpc_write_file(&session, 20, "/ext/err_final.bin", data, 1024, 512, false);
    assert(session.response_count == 1);
    assert(session.responses[0].command_id == 20);
    assert(session.responses[0].status == PB_CommandStatus_ERROR_STORAGE_DENIED);
    assert(g_storage.metrics.open_files_count == 0);

    /* Case 2: Write failure during intermediate 4096-byte flush */
    mock_storage_reset_metrics();
    g_storage.fail_write_on_call = 1;
    g_storage.fail_write_error = FSE_NOT_READY;
    mock_session_reset_capture(&session);

    /* Send 8 chunks of 512 (triggers 1st 4096-byte flush on chunk 8 with has_next=true) */
    pb_bytes_array_t* chunk = malloc(PB_BYTES_ARRAY_T_ALLOCSIZE(512));
    chunk->size = 512;
    memset(chunk->bytes, 0xCC, 512);
    for(int i = 0; i < 8; ++i) {
        PB_Main req = {
            .command_id = 21,
            .which_content = PB_Main_storage_write_request_tag,
            .has_next = true,
            .content.storage_write_request =
                {
                    .path = "/ext/err_mid.bin",
                    .has_file = true,
                    .file.data = chunk,
                },
        };
        mock_dispatch(&session, &req);
    }
    assert(session.response_count == 1);
    assert(session.responses[0].command_id == 21);
    assert(session.responses[0].status == PB_CommandStatus_ERROR_STORAGE_NOT_READY);
    assert(g_storage.metrics.open_files_count == 0);
    free(chunk);

    /* Case 3: Read failure mid-transfer */
    mock_storage_reset_metrics();
    mock_session_reset_capture(&session);
    rpc_write_file(&session, 22, "/ext/err_read.bin", data, 8192, 512, false);
    assert(session.responses[0].status == PB_CommandStatus_OK);

    mock_storage_reset_metrics();
    g_storage.fail_read_on_call = 2; /* Fail on 2nd 4096-byte batch */
    g_storage.fail_read_error = FSE_INTERNAL;
    mock_session_reset_capture(&session);
    rpc_read_file(&session, 23, "/ext/err_read.bin");
    assert(session.response_count == 1);
    assert(session.responses[0].command_id == 23);
    assert(session.responses[0].status == PB_CommandStatus_ERROR_STORAGE_INTERNAL);
    assert(g_storage.metrics.open_files_count == 0);

    free(data);
    rpc_system_storage_free(ctx);
    mock_session_free(&session);
    printf("PASS test_storage_errors\n");
}

int main(void) {
    mock_storage_init();
    test_boundary_sizes_and_paths();
    test_non_512_chunks_and_trailing_empty();
    test_1mb_batching_and_benchmark();
    test_interrupted_writes_and_teardown();
    test_storage_errors();
    mock_storage_free_all();
    return 0;
}
