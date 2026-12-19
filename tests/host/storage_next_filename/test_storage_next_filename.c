#include <furi.h>
#include <core/memmgr_heap.h>
#include <storage/storage.h>
#include <storage/storage_i.h>
#include <storage/storage_message.h>
#include <toolbox/stream/stream.h>
#include <toolbox/stream/file_stream.h>
#include <toolbox/dir_walk.h>

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define MAX_ENTRIES  512
#define MAX_NAME_LEN 256

/* ---- Minimal Furi / Storage runtime stubs ---- */

void* host_tracked_malloc(size_t size) {
    return calloc(1, size);
}

size_t memmgr_heap_get_max_free_block(void) {
    return 65536;
}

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

Stream* file_stream_alloc(Storage* storage) {
    (void)storage;
    return NULL;
}

bool file_stream_open(
    Stream* stream,
    const char* path,
    FS_AccessMode access_mode,
    FS_OpenMode open_mode) {
    (void)stream;
    (void)path;
    (void)access_mode;
    (void)open_mode;
    return false;
}

bool file_stream_close(Stream* stream) {
    (void)stream;
    return true;
}

FS_Error file_stream_get_error(Stream* stream) {
    (void)stream;
    return FSE_OK;
}

void stream_free(Stream* stream) {
    (void)stream;
}

size_t stream_copy_full(Stream* stream_from, Stream* stream_to) {
    (void)stream_from;
    (void)stream_to;
    return 0;
}

const char* filesystem_api_error_get_desc(FS_Error error_id) {
    (void)error_id;
    return "mock";
}

/* ---- Mock directory storage backend ---- */

typedef struct {
    char dir_path[128];
    bool exists;
    bool case_insensitive;
    char entries[MAX_ENTRIES][MAX_NAME_LEN];
    size_t entry_count;
    size_t cursor;
    bool dir_is_open;
} MockDir;

static MockDir g_dir;

static size_t g_total_ipc_calls = 0;
static size_t g_dir_open_calls = 0;
static size_t g_dir_close_calls = 0;
static size_t g_dir_read_calls = 0;
static size_t g_stat_calls = 0;
static size_t g_equiv_calls = 0;

static void mock_reset(const char* dir_path, bool exists, bool case_insensitive) {
    memset(&g_dir, 0, sizeof(g_dir));
    snprintf(g_dir.dir_path, sizeof(g_dir.dir_path), "%s", dir_path);
    g_dir.exists = exists;
    g_dir.case_insensitive = case_insensitive;
    g_total_ipc_calls = 0;
    g_dir_open_calls = 0;
    g_dir_close_calls = 0;
    g_dir_read_calls = 0;
    g_stat_calls = 0;
    g_equiv_calls = 0;
}

static void mock_add_entry(const char* name) {
    assert(g_dir.entry_count < MAX_ENTRIES);
    snprintf(g_dir.entries[g_dir.entry_count], MAX_NAME_LEN, "%s", name);
    g_dir.entry_count++;
}

static bool mock_name_eq(const char* a, const char* b) {
    return g_dir.case_insensitive ? (strcasecmp(a, b) == 0) : (strcmp(a, b) == 0);
}

FuriStatus
    furi_message_queue_put(FuriMessageQueue* instance, const void* msg_ptr, uint32_t timeout) {
    (void)instance;
    (void)timeout;
    const StorageMessage* msg = (const StorageMessage*)msg_ptr;
    g_total_ipc_calls++;

    switch(msg->command) {
    case StorageCommandDirOpen:
        g_dir_open_calls++;
        if(g_dir.exists && mock_name_eq(msg->data->fopen.path, g_dir.dir_path)) {
            g_dir.cursor = 0;
            g_dir.dir_is_open = true;
            msg->data->fopen.file->error_id = FSE_OK;
            msg->data->fopen.file->type = FileTypeOpenDir;
            msg->return_data->bool_value = true;
        } else {
            msg->data->fopen.file->error_id = FSE_NOT_EXIST;
            msg->return_data->bool_value = false;
        }
        break;

    case StorageCommandDirClose:
        g_dir_close_calls++;
        g_dir.dir_is_open = false;
        msg->return_data->bool_value = true;
        break;

    case StorageCommandDirRead:
        g_dir_read_calls++;
        if(g_dir.dir_is_open && g_dir.cursor < g_dir.entry_count) {
            if(msg->data->dread.name != NULL) {
                snprintf(
                    msg->data->dread.name,
                    msg->data->dread.name_length,
                    "%s",
                    g_dir.entries[g_dir.cursor]);
            }
            g_dir.cursor++;
            msg->return_data->bool_value = true;
        } else {
            msg->return_data->bool_value = false;
        }
        break;

    case StorageCommandCommonEquivalentPath:
        g_equiv_calls++;
        if(g_dir.case_insensitive) {
            msg->return_data->bool_value =
                (strcasecmp(msg->data->cequivpath.path1, msg->data->cequivpath.path2) == 0);
        } else {
            msg->return_data->bool_value =
                (strcmp(msg->data->cequivpath.path1, msg->data->cequivpath.path2) == 0);
        }
        break;

    case StorageCommandCommonStat: {
        g_stat_calls++;
        msg->return_data->error_value = FSE_NOT_EXIST;
        if(!g_dir.exists) {
            break;
        }
        const char* path = msg->data->cstat.path;
        const size_t dir_len = strlen(g_dir.dir_path);
        if(strlen(path) > dir_len + 1 && path[dir_len] == '/' &&
           (g_dir.case_insensitive ? (strncasecmp(path, g_dir.dir_path, dir_len) == 0) :
                                     (strncmp(path, g_dir.dir_path, dir_len) == 0))) {
            const char* entry = path + dir_len + 1;
            for(size_t i = 0; i < g_dir.entry_count; i++) {
                if(mock_name_eq(g_dir.entries[i], entry)) {
                    msg->return_data->error_value = FSE_OK;
                    break;
                }
            }
        }
        break;
    }

    default:
        assert(0 && "unexpected StorageCommand");
        break;
    }

    return FuriStatusOk;
}

/* ---- Tests ---- */

static void test_empty_dir(Storage* storage) {
    FuriString* next = furi_string_alloc();
    mock_reset("/ext/test", true, true);

    storage_get_next_filename(storage, "/ext/test", "capture", ".sub", next, 255);
    assert(strcmp(furi_string_get_cstr(next), "capture") == 0);
    assert(g_dir_open_calls == 1);
    assert(g_dir_close_calls == 1);
    assert(g_stat_calls == 0);
    assert(!g_dir.dir_is_open);

    furi_string_free(next);
    printf("PASS test_empty_dir\n");
}

static void test_contiguous_and_empty_ext(Storage* storage) {
    FuriString* next = furi_string_alloc();
    mock_reset("/ext/test", true, true);
    mock_add_entry("capture.sub");
    mock_add_entry("capture1.sub");
    mock_add_entry("capture2.sub");
    mock_add_entry("plain");
    mock_add_entry("plain1");

    storage_get_next_filename(storage, "/ext/test", "capture", ".sub", next, 255);
    assert(strcmp(furi_string_get_cstr(next), "capture3") == 0);
    assert(g_stat_calls == 0);

    storage_get_next_filename(storage, "/ext/test", "plain", "", next, 255);
    assert(strcmp(furi_string_get_cstr(next), "plain2") == 0);
    assert(g_stat_calls == 0);

    furi_string_free(next);
    printf("PASS test_contiguous_and_empty_ext\n");
}

static void test_hole_filling(Storage* storage) {
    FuriString* next = furi_string_alloc();
    mock_reset("/ext/test", true, true);
    mock_add_entry("hole.sub");
    mock_add_entry("hole1.sub");
    mock_add_entry("hole3.sub");
    mock_add_entry("only1.sub");

    storage_get_next_filename(storage, "/ext/test", "hole", ".sub", next, 255);
    assert(strcmp(furi_string_get_cstr(next), "hole2") == 0);
    assert(g_stat_calls == 0);

    storage_get_next_filename(storage, "/ext/test", "only", ".sub", next, 255);
    assert(strcmp(furi_string_get_cstr(next), "only") == 0);
    assert(g_stat_calls == 0);

    furi_string_free(next);
    printf("PASS test_hole_filling\n");
}

static void test_case_sensitivity(Storage* storage) {
    FuriString* next = furi_string_alloc();

    // Case-insensitive (/ext FatFs)
    mock_reset("/ext/test", true, true);
    mock_add_entry("FOO.SUB");
    mock_add_entry("Foo1.Sub");
    storage_get_next_filename(storage, "/ext/test", "foo", ".sub", next, 255);
    assert(strcmp(furi_string_get_cstr(next), "foo2") == 0);
    assert(g_stat_calls == 0);

    // Case-sensitive (/int LittleFS)
    mock_reset("/int/test", true, false);
    mock_add_entry("FOO.SUB");
    mock_add_entry("Foo1.Sub");
    storage_get_next_filename(storage, "/int/test", "foo", ".sub", next, 255);
    assert(strcmp(furi_string_get_cstr(next), "foo") == 0);

    mock_add_entry("foo.sub");
    mock_add_entry("foo1.sub");
    storage_get_next_filename(storage, "/int/test", "foo", ".sub", next, 255);
    assert(strcmp(furi_string_get_cstr(next), "foo2") == 0);
    assert(g_stat_calls == 0);

    furi_string_free(next);
    printf("PASS test_case_sensitivity\n");
}

static void test_leading_zeros_and_invalid_suffixes(Storage* storage) {
    FuriString* next = furi_string_alloc();
    mock_reset("/ext/test", true, true);
    mock_add_entry("zero.sub");
    mock_add_entry("zero0.sub");
    mock_add_entry("zero01.sub");
    mock_add_entry("zero02.sub");
    mock_add_entry("zero1a.sub");
    mock_add_entry("zero-1.sub");
    mock_add_entry("zero256.sub");
    mock_add_entry("zero9999.sub");

    storage_get_next_filename(storage, "/ext/test", "zero", ".sub", next, 255);
    assert(strcmp(furi_string_get_cstr(next), "zero1") == 0);
    assert(g_stat_calls == 0);

    furi_string_free(next);
    printf("PASS test_leading_zeros_and_invalid_suffixes\n");
}

static void test_max_len_early_return(Storage* storage) {
    FuriString* next = furi_string_alloc();
    mock_reset("/ext/test", true, true);
    mock_add_entry("limit.sub");
    mock_add_entry("limit1.sub");

    storage_get_next_filename(storage, "/ext/test", "limit", ".sub", next, 5);
    assert(strcmp(furi_string_get_cstr(next), "limit") == 0);
    assert(g_total_ipc_calls == 0);

    storage_get_next_filename(storage, "/ext/test", "limit", ".sub", next, 3);
    assert(strcmp(furi_string_get_cstr(next), "limit") == 0);
    assert(g_total_ipc_calls == 0);

    storage_get_next_filename(storage, "/ext/test", "limit", ".sub", next, 6);
    assert(strcmp(furi_string_get_cstr(next), "limit2") == 0);
    assert(g_stat_calls == 0);

    furi_string_free(next);
    printf("PASS test_max_len_early_return\n");
}

static void test_missing_dir(Storage* storage) {
    FuriString* next = furi_string_alloc();
    mock_reset("/ext/missing", false, true);

    storage_get_next_filename(storage, "/ext/missing", "file", ".sub", next, 255);
    assert(strcmp(furi_string_get_cstr(next), "file") == 0);
    assert(g_dir_open_calls == 1);
    assert(!g_dir.dir_is_open);
    assert(g_stat_calls == 0);

    furi_string_free(next);
    printf("PASS test_missing_dir\n");
}

static void test_high_collision_fallback_256(Storage* storage) {
    FuriString* next = furi_string_alloc();
    mock_reset("/ext/full", true, true);
    mock_add_entry("f.sub");
    char buf[32];
    for(uint32_t i = 1; i <= 255u; i++) {
        snprintf(buf, sizeof(buf), "f%lu.sub", (unsigned long)i);
        mock_add_entry(buf);
    }

    // All 256 bitset slots full -> falls back to stat at 256 (1 stat call)
    storage_get_next_filename(storage, "/ext/full", "f", ".sub", next, 255);
    assert(strcmp(furi_string_get_cstr(next), "f256") == 0);
    assert(g_stat_calls == 1);

    // Add 256 and 257 -> fallback probes 256, 257, 258 (3 stat calls)
    mock_add_entry("f256.sub");
    mock_add_entry("F257.SUB");
    g_stat_calls = 0;
    storage_get_next_filename(storage, "/ext/full", "f", ".sub", next, 255);
    assert(strcmp(furi_string_get_cstr(next), "f258") == 0);
    assert(g_stat_calls == 3);

    furi_string_free(next);
    printf("PASS test_high_collision_fallback_256\n");
}

static void test_100_file_single_pass_complexity(Storage* storage) {
    FuriString* next = furi_string_alloc();
    mock_reset("/ext/bench", true, true);
    mock_add_entry("bench.sub");
    char buf[32];
    for(uint32_t i = 1; i < 100u; i++) {
        snprintf(buf, sizeof(buf), "bench%lu.sub", (unsigned long)i);
        mock_add_entry(buf);
    }
    for(uint32_t i = 0; i < 50u; i++) {
        snprintf(buf, sizeof(buf), "other_%lu.txt", (unsigned long)i);
        mock_add_entry(buf);
    }

    storage_get_next_filename(storage, "/ext/bench", "bench", ".sub", next, 255);
    assert(strcmp(furi_string_get_cstr(next), "bench100") == 0);
    assert(g_stat_calls == 0);
    assert(g_dir_open_calls == 1);
    assert(g_dir_close_calls == 1);
    assert(g_dir_read_calls == 151);

    furi_string_free(next);
    printf(
        "PASS test_100_file_single_pass_complexity (D=150: %zu dir_read, %zu stat)\n",
        g_dir_read_calls,
        g_stat_calls);
}

int main(void) {
    Storage storage;
    memset(&storage, 0, sizeof(storage));

    test_empty_dir(&storage);
    test_contiguous_and_empty_ext(&storage);
    test_hole_filling(&storage);
    test_case_sensitivity(&storage);
    test_leading_zeros_and_invalid_suffixes(&storage);
    test_max_len_early_return(&storage);
    test_missing_dir(&storage);
    test_high_collision_fallback_256(&storage);
    test_100_file_single_pass_complexity(&storage);
    return 0;
}
