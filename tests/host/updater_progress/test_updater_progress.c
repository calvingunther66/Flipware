#include "update_task.h"
#include "update_task_i.h"

#include <toolbox/tar/tar_archive.h>
#include <toolbox/compress.h>
#include <storage/storage.h>
#include <update_util/update_operation.h>
#include <furi.h>

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- Minimal in-memory Storage + Furi stubs ---- */

#define MAX_FILES    16
#define MAX_PATH_LEN 256

typedef struct {
    bool used;
    char path[MAX_PATH_LEN];
    uint8_t* data;
    size_t size;
    size_t cap;
} MemFile;

struct Storage {
    MemFile files[MAX_FILES];
    size_t tell_calls;
    size_t size_calls;
    size_t read_calls;
};

struct File {
    Storage* storage;
    MemFile* mem;
    size_t pos;
    bool open;
};

struct FuriThread {
    int dummy;
};

static Storage g_storage;

static void mock_storage_reset(void) {
    for(size_t i = 0; i < MAX_FILES; i++) {
        free(g_storage.files[i].data);
    }
    memset(&g_storage, 0, sizeof(g_storage));
}

static MemFile* mock_find_file(Storage* storage, const char* path) {
    for(size_t i = 0; i < MAX_FILES; i++) {
        if(storage->files[i].used && strcmp(storage->files[i].path, path) == 0) {
            return &storage->files[i];
        }
    }
    return NULL;
}

static MemFile* mock_create_file(Storage* storage, const char* path) {
    MemFile* existing = mock_find_file(storage, path);
    if(existing) {
        existing->size = 0;
        return existing;
    }
    for(size_t i = 0; i < MAX_FILES; i++) {
        if(!storage->files[i].used) {
            storage->files[i].used = true;
            strncpy(storage->files[i].path, path, MAX_PATH_LEN - 1);
            storage->files[i].path[MAX_PATH_LEN - 1] = '\0';
            storage->files[i].data = NULL;
            storage->files[i].size = 0;
            storage->files[i].cap = 0;
            return &storage->files[i];
        }
    }
    abort();
}

void furi_delay_ms(uint32_t milliseconds) {
    UNUSED(milliseconds);
}

void* furi_record_open(const char* name) {
    UNUSED(name);
    return &g_storage;
}

void furi_record_close(const char* name) {
    UNUSED(name);
}

FuriThread* furi_thread_alloc_ex(
    const char* name,
    uint32_t stack_size,
    FuriThreadCallback callback,
    void* context) {
    UNUSED(name);
    UNUSED(stack_size);
    UNUSED(callback);
    UNUSED(context);
    return calloc(1, sizeof(FuriThread));
}

void furi_thread_free(FuriThread* thread) {
    free(thread);
}

void furi_thread_set_state_callback(FuriThread* thread, FuriThreadStateCallback callback) {
    UNUSED(thread);
    UNUSED(callback);
}

void furi_thread_set_callback(FuriThread* thread, FuriThreadCallback callback) {
    UNUSED(thread);
    UNUSED(callback);
}

void furi_thread_start(FuriThread* thread) {
    UNUSED(thread);
}

void furi_thread_join(FuriThread* thread) {
    UNUSED(thread);
}

FuriThreadState furi_thread_get_state(FuriThread* thread) {
    UNUSED(thread);
    return FuriThreadStateStopped;
}

int32_t furi_thread_get_return_code(FuriThread* thread) {
    UNUSED(thread);
    return UPDATE_TASK_NOERR;
}

void furi_hal_power_reset(void) {
}

FuriHalRtcBootMode furi_hal_rtc_get_boot_mode(void) {
    return FuriHalRtcBootModePostUpdate;
}

bool furi_hal_version_do_i_belong_here(void) {
    return true;
}

uint8_t furi_hal_version_get_hw_target(void) {
    return 7;
}

int32_t update_task_worker_backup_restore(void* context) {
    UNUSED(context);
    return UPDATE_TASK_NOERR;
}

int32_t update_task_worker_flash_writer(void* context) {
    UNUSED(context);
    return UPDATE_TASK_NOERR;
}

UpdateManifest* update_manifest_alloc(void) {
    UpdateManifest* m = calloc(1, sizeof(UpdateManifest));
    m->radio_image = furi_string_alloc();
    m->firmware_dfu_image = furi_string_alloc();
    m->resource_bundle = furi_string_alloc();
    m->splash_file = furi_string_alloc();
    return m;
}

void update_manifest_free(UpdateManifest* m) {
    furi_string_free(m->radio_image);
    furi_string_free(m->firmware_dfu_image);
    furi_string_free(m->resource_bundle);
    furi_string_free(m->splash_file);
    free(m);
}

bool update_manifest_init(UpdateManifest* m, const char* manifest_filename) {
    UNUSED(manifest_filename);
    m->manifest_version = UPDATE_OPERATION_MIN_MANIFEST_VERSION;
    m->target = 7;
    furi_string_set_str(m->resource_bundle, "resources.tar");
    return true;
}

bool update_manifest_has_obdata(UpdateManifest* m) {
    return m->has_obdata;
}

bool update_operation_get_current_package_manifest_path(Storage* storage, FuriString* out_path) {
    UNUSED(storage);
    furi_string_set_str(out_path, "/ext/update/update.fuf");
    return true;
}

File* storage_file_alloc(Storage* storage) {
    File* f = calloc(1, sizeof(File));
    f->storage = storage;
    return f;
}

void storage_file_free(File* file) {
    if(!file) return;
    storage_file_close(file);
    free(file);
}

bool storage_file_open(
    File* file,
    const char* path,
    FS_AccessMode access_mode,
    FS_OpenMode open_mode) {
    UNUSED(access_mode);
    if(open_mode == FSOM_CREATE_ALWAYS) {
        file->mem = mock_create_file(file->storage, path);
        file->pos = 0;
        file->open = true;
        return true;
    }
    MemFile* mf = mock_find_file(file->storage, path);
    if(!mf) {
        file->open = false;
        return false;
    }
    file->mem = mf;
    file->pos = 0;
    file->open = true;
    return true;
}

bool storage_file_close(File* file) {
    file->open = false;
    file->mem = NULL;
    file->pos = 0;
    return true;
}

bool storage_file_is_open(File* file) {
    return file && file->open;
}

bool storage_file_exists(Storage* storage, const char* path) {
    return mock_find_file(storage, path) != NULL;
}

size_t storage_file_read(File* file, void* buff, size_t bytes_to_read) {
    if(!file || !file->open || !file->mem) return 0;
    file->storage->read_calls++;
    if(file->pos >= file->mem->size) return 0;
    size_t avail = file->mem->size - file->pos;
    size_t to_copy = bytes_to_read < avail ? bytes_to_read : avail;
    memcpy(buff, file->mem->data + file->pos, to_copy);
    file->pos += to_copy;
    return to_copy;
}

size_t storage_file_write(File* file, const void* buff, size_t bytes_to_write) {
    if(!file || !file->open || !file->mem) return 0;
    size_t needed = file->pos + bytes_to_write;
    if(needed > file->mem->cap) {
        size_t new_cap = file->mem->cap ? file->mem->cap * 2 : 1024;
        while(new_cap < needed) {
            new_cap *= 2;
        }
        uint8_t* grown = realloc(file->mem->data, new_cap);
        assert(grown != NULL);
        file->mem->data = grown;
        file->mem->cap = new_cap;
    }
    memcpy(file->mem->data + file->pos, buff, bytes_to_write);
    file->pos += bytes_to_write;
    if(file->pos > file->mem->size) {
        file->mem->size = file->pos;
    }
    return bytes_to_write;
}

bool storage_file_seek(File* file, uint32_t offset, bool from_start) {
    if(!file || !file->open || !file->mem) return false;
    file->pos = from_start ? offset : (file->pos + offset);
    return true;
}

uint64_t storage_file_tell(File* file) {
    if(file && file->storage) {
        file->storage->tell_calls++;
    }
    return (file && file->open) ? file->pos : 0;
}

uint64_t storage_file_size(File* file) {
    if(file && file->storage) {
        file->storage->size_calls++;
    }
    return (file && file->open && file->mem) ? file->mem->size : 0;
}

bool storage_dir_open(File* file, const char* path) {
    UNUSED(file);
    UNUSED(path);
    return false;
}

bool storage_dir_read(File* file, FileInfo* fileinfo, char* name, uint16_t name_length) {
    UNUSED(file);
    UNUSED(fileinfo);
    UNUSED(name);
    UNUSED(name_length);
    return false;
}

bool file_info_is_dir(const FileInfo* file_info) {
    return file_info && (file_info->flags & FSF_DIRECTORY);
}

bool storage_simply_mkdir(Storage* storage, const char* path) {
    UNUSED(storage);
    UNUSED(path);
    return true;
}

/* Unused CompressStreamDecoder symbols required by tar_archive.c */
CompressStreamDecoder* compress_stream_decoder_alloc(
    CompressType type,
    const void* config,
    CompressIoCallback read_cb,
    void* read_context) {
    UNUSED(type);
    UNUSED(config);
    UNUSED(read_cb);
    UNUSED(read_context);
    return NULL;
}
void compress_stream_decoder_free(CompressStreamDecoder* instance) {
    UNUSED(instance);
}
bool compress_stream_decoder_read(
    CompressStreamDecoder* instance,
    uint8_t* data_out,
    size_t data_out_size) {
    UNUSED(instance);
    UNUSED(data_out);
    UNUSED(data_out_size);
    return false;
}
bool compress_stream_decoder_seek(CompressStreamDecoder* instance, size_t position) {
    UNUSED(instance);
    UNUSED(position);
    return false;
}
size_t compress_stream_decoder_tell(CompressStreamDecoder* instance) {
    UNUSED(instance);
    return 0;
}
bool compress_stream_decoder_rewind(CompressStreamDecoder* instance) {
    UNUSED(instance);
    return false;
}

/* ---- Progress callback spy ---- */

typedef struct {
    size_t call_count;
    char last_status[128];
    uint8_t last_pct;
    bool last_failed;
} ProgressSpy;

static void progress_spy_cb(const char* status, const uint8_t pct, bool failed, void* state) {
    ProgressSpy* spy = state;
    spy->call_count++;
    strncpy(spy->last_status, status, sizeof(spy->last_status) - 1);
    spy->last_status[sizeof(spy->last_status) - 1] = '\0';
    spy->last_pct = pct;
    spy->last_failed = failed;
}

static void free_task(UpdateTask* task) {
    /* update_task_free in update_task.c doesn't free state.status; free it for ASan cleanliness */
    furi_string_free(task->state.status);
    update_task_free(task);
}

/* ---- Tests ---- */

static void test_progress_skips_unchanged_percentage(void) {
    mock_storage_reset();
    UpdateTask* task = update_task_alloc();
    ProgressSpy spy = {0};
    update_task_set_progress_cb(task, progress_spy_cb, &spy);
    task->state.groups = UpdateTaskStageGroupPreUpdate | UpdateTaskStageGroupPostUpdate |
                         UpdateTaskStageGroupResources;
    task->state.total_progress_points = 460;

    update_task_set_progress(task, UpdateTaskStageResourcesFileUnpack, 0);
    assert(spy.call_count == 1);
    assert(strcmp(spy.last_status, "Extracting resources 0%") == 0);
    assert(!spy.last_failed);

    /* Duplicate 0% updates must be skipped */
    for(int i = 0; i < 50; i++) {
        update_task_set_progress(task, UpdateTaskStageProgress, 0);
    }
    assert(spy.call_count == 1);

    /* Each distinct percentage 1..100 dispatches exactly once despite duplicates */
    for(uint8_t pct = 1; pct <= 100; pct++) {
        for(int dup = 0; dup < 10; dup++) {
            update_task_set_progress(task, UpdateTaskStageProgress, pct);
        }
        char expected[64];
        snprintf(expected, sizeof(expected), "Extracting resources %u%%", pct);
        assert(spy.call_count == (size_t)(1 + pct));
        assert(strcmp(spy.last_status, expected) == 0);
    }
    assert(spy.call_count == 101);

    free_task(task);
    printf("PASS: test_progress_skips_unchanged_percentage\n");
}

static void test_concrete_stage_transitions_always_dispatch(void) {
    mock_storage_reset();
    UpdateTask* task = update_task_alloc();
    ProgressSpy spy = {0};
    update_task_set_progress_cb(task, progress_spy_cb, &spy);
    task->state.groups = UpdateTaskStageGroupPreUpdate | UpdateTaskStageGroupResources;
    task->state.total_progress_points = 455;

    /* Transition 0 -> 0 across concrete stages must always dispatch */
    update_task_set_progress(task, UpdateTaskStageResourcesFileCleanup, 0);
    assert(spy.call_count == 1);
    assert(strcmp(spy.last_status, "Cleaning up files 0%") == 0);

    update_task_set_progress(task, UpdateTaskStageResourcesDirCleanup, 0);
    assert(spy.call_count == 2);
    assert(strcmp(spy.last_status, "Cleaning up directories 0%") == 0);

    update_task_set_progress(task, UpdateTaskStageResourcesFileUnpack, 0);
    assert(spy.call_count == 3);
    assert(strcmp(spy.last_status, "Extracting resources 0%") == 0);

    /* Concrete retry of same stage at same percentage (like update_task_parse_manifest retry) */
    update_task_set_progress(task, UpdateTaskStageReadManifest, 0);
    assert(spy.call_count == 4);
    assert(strcmp(spy.last_status, "Loading update manifest 0%") == 0);

    update_task_set_progress(task, UpdateTaskStageReadManifest, 0);
    assert(spy.call_count == 5);
    assert(strcmp(spy.last_status, "Loading update manifest 0%") == 0);

    free_task(task);
    printf("PASS: test_concrete_stage_transitions_always_dispatch\n");
}

static void test_error_states_bypass_early_return(void) {
    mock_storage_reset();
    UpdateTask* task = update_task_alloc();
    ProgressSpy spy = {0};
    update_task_set_progress_cb(task, progress_spy_cb, &spy);

    update_task_set_progress(task, UpdateTaskStageResourcesFileUnpack, 42);
    assert(spy.call_count == 1);
    assert(!spy.last_failed);

    /* Error state with identical progress value must still dispatch */
    update_task_set_progress(task, UpdateTaskStageError, 42);
    assert(spy.call_count == 2);
    assert(spy.last_failed);
    assert(strstr(spy.last_status, "#[15-42]") != NULL);

    /* Subsequent error state must not override existing error */
    update_task_set_progress(task, UpdateTaskStageOBError, 0);
    assert(spy.call_count == 2);

    free_task(task);

    /* Test UpdateTaskStageOBError from non-error state at 0% -> 0% */
    task = update_task_alloc();
    memset(&spy, 0, sizeof(spy));
    update_task_set_progress_cb(task, progress_spy_cb, &spy);
    update_task_set_progress(task, UpdateTaskStageOBValidation, 0);
    assert(spy.call_count == 1);
    update_task_set_progress(task, UpdateTaskStageOBError, 0);
    assert(spy.call_count == 2);
    assert(spy.last_failed);

    free_task(task);
    printf("PASS: test_error_states_bypass_early_return\n");
}

static void test_parse_manifest_dispatches_all_steps(void) {
    mock_storage_reset();
    UpdateTask* task = update_task_alloc();
    ProgressSpy spy = {0};
    update_task_set_progress_cb(task, progress_spy_cb, &spy);

    assert(update_task_parse_manifest(task));
    /* Steps: ReadManifest(0), 13, 20, 30, 40, 50, 60, 80, 100 = 9 callbacks */
    assert(spy.call_count == 9);
    assert(strcmp(spy.last_status, "Loading update manifest 100%") == 0);
    assert(!spy.last_failed);

    /* Retry must dispatch all 9 steps again */
    assert(update_task_parse_manifest(task));
    assert(spy.call_count == 18);

    free_task(task);
    printf("PASS: test_parse_manifest_dispatches_all_steps\n");
}

typedef struct {
    UpdateTask* task;
    size_t tar_cb_count;
} UnpackBridgeCtx;

static void unpack_bridge_cb(size_t progress, size_t total, void* context) {
    UnpackBridgeCtx* ctx = context;
    ctx->tar_cb_count++;
    update_task_set_progress(
        ctx->task, UpdateTaskStageProgress, (uint8_t)((progress * 100) / (total + 1)));
}

static void test_bundle_unpack_ipc_and_callback_budget(void) {
    mock_storage_reset();

    /* Build a ~2 MiB tar bundle (~205 10 KiB chunks) */
    const size_t file_size = 512 * 1024;
    uint8_t* payload = malloc(file_size);
    assert(payload != NULL);
    for(size_t i = 0; i < file_size; i++) {
        payload[i] = (uint8_t)(i & 0xFF);
    }

    TarArchive* writer = tar_archive_alloc(&g_storage);
    assert(tar_archive_open(writer, "/ext/resources.tar", TarOpenModeWrite));
    assert(tar_archive_store_data(writer, "f1.bin", payload, (int32_t)file_size));
    assert(tar_archive_store_data(writer, "f2.bin", payload, (int32_t)file_size));
    assert(tar_archive_store_data(writer, "f3.bin", payload, (int32_t)file_size));
    assert(tar_archive_store_data(writer, "f4.bin", payload, (int32_t)file_size));
    assert(tar_archive_finalize(writer));
    tar_archive_free(writer);
    free(payload);

    UpdateTask* task = update_task_alloc();
    ProgressSpy spy = {0};
    update_task_set_progress_cb(task, progress_spy_cb, &spy);
    task->state.groups = UpdateTaskStageGroupPreUpdate | UpdateTaskStageGroupResources;
    task->state.total_progress_points = 455;

    g_storage.tell_calls = 0;
    g_storage.size_calls = 0;

    TarArchive* reader = tar_archive_alloc(&g_storage);
    assert(tar_archive_open(reader, "/ext/resources.tar", TarOpenModeRead));
    update_task_set_progress(task, UpdateTaskStageResourcesFileUnpack, 0);

    UnpackBridgeCtx bridge = {.task = task, .tar_cb_count = 0};
    tar_archive_set_read_callback(reader, unpack_bridge_cb, &bridge);
    assert(tar_archive_unpack_to(reader, "/ext/out", NULL));
    tar_archive_free(reader);

    /* 2 MiB across 4 files = 208 10 KiB chunks */
    assert(bridge.tar_cb_count >= 200);
    /* Storage IPC: 0 tell calls and only 1 size call on open */
    assert(g_storage.tell_calls == 0);
    assert(g_storage.size_calls == 1);
    /* Updater status_change_cb: at most 101 dispatches (0%..100%) instead of 209 */
    assert(spy.call_count <= 101);
    assert(spy.call_count >= 95);

    free_task(task);
    printf(
        "PASS: test_bundle_unpack_ipc_and_callback_budget (chunks=%zu, tell=%zu, size=%zu, status_cb=%zu)\n",
        bridge.tar_cb_count,
        g_storage.tell_calls,
        g_storage.size_calls,
        spy.call_count);
}

int main(void) {
    test_progress_skips_unchanged_percentage();
    test_concrete_stage_transitions_always_dispatch();
    test_error_states_bypass_early_return();
    test_parse_manifest_dispatches_all_steps();
    test_bundle_unpack_ipc_and_callback_budget();
    mock_storage_reset();
    printf("All updater_progress tests passed!\n");
    return 0;
}
