#include <furi.h>
#include <core/memmgr_heap.h>
#include <storage/storage.h>
#include <storage/storage_i.h>
#include <storage/storage_message.h>
#include <toolbox/stream/stream.h>
#include <toolbox/stream/file_stream.h>
#include <toolbox/dir_walk.h>
#include <validators.h>

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define MAX_ENTRIES  64
#define MAX_PATH_LEN 256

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

FS_Error dir_walk_get_error(DirWalk* dir_walk) {
    (void)dir_walk;
    return FSE_INTERNAL;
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

/* ---- Mock Storage backend (supports /ext case-insensitive and /int case-sensitive) ---- */

typedef struct {
    char path[MAX_PATH_LEN];
    char data[64];
    bool is_dir;
    bool in_use;
} MockEntry;

static MockEntry g_entries[MAX_ENTRIES];
static size_t g_remove_calls = 0;
static size_t g_rename_calls = 0;

static Storage g_storage = {.message_queue = (FuriMessageQueue*)1};

void* furi_record_open(const char* name) {
    assert(strcmp(name, RECORD_STORAGE) == 0);
    return &g_storage;
}

void furi_record_close(const char* name) {
    assert(strcmp(name, RECORD_STORAGE) == 0);
}

static bool path_is_ext(const char* path) {
    return strncmp(path, "/ext/", 5) == 0 || strcmp(path, "/ext") == 0;
}

static bool path_is_int(const char* path) {
    return strncmp(path, "/int/", 5) == 0 || strcmp(path, "/int") == 0;
}

static bool paths_match(const char* a, const char* b) {
    if(path_is_ext(a) && path_is_ext(b)) {
        return strcasecmp(a, b) == 0;
    }
    if(path_is_int(a) && path_is_int(b)) {
        return strcmp(a, b) == 0;
    }
    return false;
}

static bool path_is_subdir_mock(const char* parent, const char* child) {
    char p1[MAX_PATH_LEN];
    char p2[MAX_PATH_LEN];
    snprintf(p1, sizeof(p1), "%s/", parent);
    snprintf(p2, sizeof(p2), "%s/", child);
    size_t len = strlen(p1);
    if(strlen(p2) < len) return false;
    p2[len] = '\0';
    return paths_match(p1, p2);
}

static MockEntry* find_entry(const char* path) {
    for(size_t i = 0; i < MAX_ENTRIES; i++) {
        if(g_entries[i].in_use && paths_match(g_entries[i].path, path)) {
            return &g_entries[i];
        }
    }
    return NULL;
}

static bool has_exact_entry(const char* path) {
    for(size_t i = 0; i < MAX_ENTRIES; i++) {
        if(g_entries[i].in_use && strcmp(g_entries[i].path, path) == 0) {
            return true;
        }
    }
    return false;
}

static void mock_reset(void) {
    memset(g_entries, 0, sizeof(g_entries));
    g_remove_calls = 0;
    g_rename_calls = 0;
}

static void mock_add(const char* path, const char* data, bool is_dir) {
    for(size_t i = 0; i < MAX_ENTRIES; i++) {
        if(!g_entries[i].in_use) {
            g_entries[i].in_use = true;
            snprintf(g_entries[i].path, sizeof(g_entries[i].path), "%s", path);
            snprintf(g_entries[i].data, sizeof(g_entries[i].data), "%s", data ? data : "");
            g_entries[i].is_dir = is_dir;
            return;
        }
    }
    assert(false && "mock entry table full");
}

FuriStatus furi_message_queue_put(FuriMessageQueue* mq_id, const void* msg_ptr, uint32_t timeout) {
    (void)mq_id;
    (void)timeout;
    const StorageMessage* msg = msg_ptr;

    switch(msg->command) {
    case StorageCommandCommonStat: {
        MockEntry* e = find_entry(msg->data->cstat.path);
        if(!e) {
            msg->return_data->error_value = FSE_NOT_EXIST;
        } else {
            if(msg->data->cstat.fileinfo) {
                msg->data->cstat.fileinfo->size = strlen(e->data);
                msg->data->cstat.fileinfo->flags = e->is_dir ? FSF_DIRECTORY : 0;
            }
            msg->return_data->error_value = FSE_OK;
        }
        break;
    }
    case StorageCommandCommonRemove: {
        g_remove_calls++;
        MockEntry* e = find_entry(msg->data->path.path);
        if(!e) {
            msg->return_data->error_value = FSE_NOT_EXIST;
        } else {
            e->in_use = false;
            msg->return_data->error_value = FSE_OK;
        }
        break;
    }
    case StorageCommandCommonRename: {
        g_rename_calls++;
        MockEntry* old_e = find_entry(msg->data->rename.old);
        if(!old_e) {
            msg->return_data->error_value = FSE_NOT_EXIST;
            break;
        }
        MockEntry* new_e = find_entry(msg->data->rename.new);
        if(new_e && new_e != old_e) {
            msg->return_data->error_value = FSE_EXIST;
            break;
        }
        snprintf(old_e->path, sizeof(old_e->path), "%s", msg->data->rename.new);
        msg->return_data->error_value = FSE_OK;
        break;
    }
    case StorageCommandCommonEquivalentPath: {
        if(msg->data->cequivpath.check_subdir) {
            msg->return_data->bool_value =
                path_is_subdir_mock(msg->data->cequivpath.path1, msg->data->cequivpath.path2);
        } else {
            msg->return_data->bool_value =
                paths_match(msg->data->cequivpath.path1, msg->data->cequivpath.path2);
        }
        break;
    }
    default:
        assert(false && "unexpected storage command");
    }

    return FuriStatusOk;
}

static void test_storage_common_rename_ext(void) {
    mock_reset();
    mock_add("/ext/file.txt", "hello", false);
    mock_add("/ext/other.txt", "world", false);

    // Case-only rename must NOT remove the source file and must execute rename
    assert(storage_common_rename(&g_storage, "/ext/file.txt", "/ext/File.txt") == FSE_OK);
    assert(g_remove_calls == 0);
    assert(g_rename_calls == 1);
    assert(has_exact_entry("/ext/File.txt"));
    assert(!has_exact_entry("/ext/file.txt"));
    assert(strcmp(find_entry("/ext/File.txt")->data, "hello") == 0);

    // Identical-path rename is a no-op (no rename IPC)
    assert(storage_common_rename(&g_storage, "/ext/File.txt", "/ext/File.txt") == FSE_OK);
    assert(g_remove_calls == 0);
    assert(g_rename_calls == 1);

    // Overwriting a different existing file still removes destination and renames
    assert(storage_common_rename(&g_storage, "/ext/File.txt", "/ext/other.txt") == FSE_OK);
    assert(g_remove_calls == 1);
    assert(g_rename_calls == 2);
    assert(has_exact_entry("/ext/other.txt"));
    assert(strcmp(find_entry("/ext/other.txt")->data, "hello") == 0);

    printf("PASS: storage_common_rename on /ext\n");
}

static void test_storage_common_rename_safe_ext(void) {
    mock_reset();
    mock_add("/ext/note.txt", "abc", false);
    mock_add("/ext/other.txt", "xyz", false);

    // Case-only rename succeeds via storage_common_rename_safe
    assert(storage_common_rename_safe(&g_storage, "/ext/note.txt", "/ext/Note.TXT") == FSE_OK);
    assert(g_rename_calls == 1);
    assert(has_exact_entry("/ext/Note.TXT"));
    assert(!has_exact_entry("/ext/note.txt"));
    assert(strcmp(find_entry("/ext/Note.TXT")->data, "abc") == 0);

    // Identical-path no-op returns FSE_OK without issuing rename IPC
    assert(storage_common_rename_safe(&g_storage, "/ext/Note.TXT", "/ext/Note.TXT") == FSE_OK);
    assert(g_rename_calls == 1);

    // Collision with different existing file (exact and different case) returns FSE_EXIST
    assert(storage_common_rename_safe(&g_storage, "/ext/Note.TXT", "/ext/other.txt") == FSE_EXIST);
    assert(storage_common_rename_safe(&g_storage, "/ext/Note.TXT", "/ext/OTHER.TXT") == FSE_EXIST);
    assert(g_rename_calls == 1);
    assert(has_exact_entry("/ext/Note.TXT"));
    assert(has_exact_entry("/ext/other.txt"));

    printf("PASS: storage_common_rename_safe on /ext\n");
}

static void test_storage_rename_dirs_and_int(void) {
    mock_reset();
    mock_add("/ext/mydir", "", true);
    mock_add("/int/a.txt", "1", false);
    mock_add("/int/A.txt", "2", false);

    // Directory self/case-only/subdir renames remain FSE_INVALID_NAME
    assert(storage_common_rename(&g_storage, "/ext/mydir", "/ext/mydir") == FSE_INVALID_NAME);
    assert(storage_common_rename(&g_storage, "/ext/mydir", "/ext/MyDir") == FSE_INVALID_NAME);
    assert(storage_common_rename(&g_storage, "/ext/mydir", "/ext/mydir/sub") == FSE_INVALID_NAME);
    assert(storage_common_rename_safe(&g_storage, "/ext/mydir", "/ext/mydir") == FSE_INVALID_NAME);
    assert(storage_common_rename_safe(&g_storage, "/ext/mydir", "/ext/MyDir") == FSE_INVALID_NAME);

    // Case-sensitive /int: colliding rename onto existing /int/A.txt must fail in _safe
    assert(storage_common_rename_safe(&g_storage, "/int/a.txt", "/int/A.txt") == FSE_EXIST);
    // Non-colliding case change on /int succeeds
    assert(storage_common_rename_safe(&g_storage, "/int/a.txt", "/int/a.TXT") == FSE_OK);
    assert(has_exact_entry("/int/a.TXT"));
    assert(has_exact_entry("/int/A.txt"));

    printf("PASS: directory renames and case-sensitive /int storage\n");
}

static void test_validator_is_file(void) {
    mock_reset();
    mock_add("/ext/subghz/signal.sub", "data", false);
    mock_add("/ext/subghz/other.sub", "data2", false);
    mock_add("/int/foo.txt", "1", false);
    mock_add("/int/Foo.txt", "2", false);

    FuriString* err = furi_string_alloc();

    // Case-insensitive /ext: allow exact name and case-only edits, reject different existing file
    ValidatorIsFile* v_ext = validator_is_file_alloc_init("/ext/subghz", ".sub", "signal");
    assert(validator_is_file_callback("signal", err, v_ext) == true);
    assert(validator_is_file_callback("Signal", err, v_ext) == true);
    assert(validator_is_file_callback("SIGNAL", err, v_ext) == true);
    assert(validator_is_file_callback("newname", err, v_ext) == true);

    furi_string_reset(err);
    assert(validator_is_file_callback("other", err, v_ext) == false);
    assert(furi_string_size(err) > 0);

    furi_string_reset(err);
    assert(validator_is_file_callback("OTHER", err, v_ext) == false);
    assert(furi_string_size(err) > 0);
    validator_is_file_free(v_ext);

    // Case-sensitive /int: reject case-only edit when target already exists as a distinct file
    ValidatorIsFile* v_int = validator_is_file_alloc_init("/int", ".txt", "foo");
    assert(validator_is_file_callback("foo", err, v_int) == true);
    assert(validator_is_file_callback("FOO", err, v_int) == true);
    furi_string_reset(err);
    assert(validator_is_file_callback("Foo", err, v_int) == false);
    assert(furi_string_size(err) > 0);
    validator_is_file_free(v_int);

    // New file (current_name == NULL): reject existing regardless of case on /ext
    ValidatorIsFile* v_new = validator_is_file_alloc_init("/ext/subghz", ".sub", NULL);
    assert(validator_is_file_callback("SIGNAL", err, v_new) == false);
    assert(validator_is_file_callback("fresh", err, v_new) == true);
    validator_is_file_free(v_new);

    furi_string_free(err);
    printf("PASS: validator_is_file_callback\n");
}

int main(void) {
    test_storage_common_rename_ext();
    test_storage_common_rename_safe_ext();
    test_storage_rename_dirs_and_int();
    test_validator_is_file();
    return 0;
}
