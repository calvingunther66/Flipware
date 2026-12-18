#include <furi.h>
#include <core/memmgr_heap.h>
#include <storage/storage.h>
#include <storage/storage_i.h>
#include <storage/storage_message.h>
#include <toolbox/dir_walk.h>

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* ---- Tracked runtime metrics ---- */

struct FuriEventFlag {
    uint32_t flags;
    bool alive;
};

struct FuriPubSubSubscription {
    FuriPubSubCallback callback;
    void* context;
    bool active;
};

typedef struct {
    size_t heap_allocs;
    size_t event_flag_allocs;
    size_t event_flag_frees;
    size_t event_flag_waits;
    size_t pubsub_subscribes;
    size_t pubsub_unsubscribes;
    size_t open_ipc_calls;
    size_t close_ipc_calls;
} Metrics;

static Metrics g_metrics;

typedef struct {
    bool is_open;
    bool exists;
    FS_Error fixed_error;
    size_t busy_count;
    bool release_on_subscribe;
    size_t spurious_waits;
    StorageEventType close_event_type;
} OpenScenario;

static OpenScenario g_scenario;
static FuriPubSubSubscription* g_active_sub = NULL;

static void reset_state(void) {
    memset(&g_metrics, 0, sizeof(g_metrics));
    memset(&g_scenario, 0, sizeof(g_scenario));
    g_scenario.exists = true;
    g_scenario.close_event_type = StorageEventTypeFileClose;
    g_active_sub = NULL;
}

static void publish_close_event(StorageEventType type) {
    if(g_active_sub && g_active_sub->active) {
        StorageEvent ev = {.type = type};
        g_active_sub->callback(&ev, g_active_sub->context);
    }
}

/* ---- Allocation tracker ---- */

void* host_tracked_malloc(size_t size) {
    g_metrics.heap_allocs++;
    return calloc(1, size);
}

size_t memmgr_heap_get_max_free_block(void) {
    return 65536;
}

/* ---- Furi / Storage runtime stubs ---- */

FuriThreadId furi_thread_get_current_id(void) {
    return (FuriThreadId)1;
}

FuriEventFlag* furi_event_flag_alloc(void) {
    g_metrics.event_flag_allocs++;
    FuriEventFlag* ev = calloc(1, sizeof(FuriEventFlag));
    assert(ev != NULL);
    ev->alive = true;
    return ev;
}

void furi_event_flag_free(FuriEventFlag* instance) {
    assert(instance != NULL);
    assert(instance->alive);
    instance->alive = false;
    g_metrics.event_flag_frees++;
    free(instance);
}

uint32_t furi_event_flag_set(FuriEventFlag* instance, uint32_t flags) {
    assert(instance != NULL);
    assert(instance->alive);
    instance->flags |= flags;
    return instance->flags;
}

uint32_t furi_event_flag_wait(
    FuriEventFlag* instance,
    uint32_t flags,
    uint32_t options,
    uint32_t timeout) {
    (void)options;
    (void)timeout;
    assert(instance != NULL);
    assert(instance->alive);
    g_metrics.event_flag_waits++;

    if((instance->flags & flags) == 0) {
        if(g_scenario.spurious_waits > 0) {
            g_scenario.spurious_waits--;
            publish_close_event(g_scenario.close_event_type);
        } else if(g_scenario.busy_count > 0) {
            g_scenario.busy_count = 0;
            publish_close_event(g_scenario.close_event_type);
        }
    }

    uint32_t matched = instance->flags & flags;
    assert(matched != 0);
    instance->flags &= ~flags;
    return matched;
}

FuriPubSubSubscription*
    furi_pubsub_subscribe(FuriPubSub* pubsub, FuriPubSubCallback callback, void* callback_context) {
    (void)pubsub;
    assert(callback != NULL);
    g_metrics.pubsub_subscribes++;

    if(g_scenario.release_on_subscribe) {
        g_scenario.release_on_subscribe = false;
        g_scenario.busy_count = 0;
        /* Close event happens before waiter is subscribed (lost event window) */
    }

    FuriPubSubSubscription* sub = calloc(1, sizeof(FuriPubSubSubscription));
    assert(sub != NULL);
    sub->callback = callback;
    sub->context = callback_context;
    sub->active = true;
    g_active_sub = sub;
    return sub;
}

void furi_pubsub_unsubscribe(FuriPubSub* pubsub, FuriPubSubSubscription* pubsub_subscription) {
    (void)pubsub;
    assert(pubsub_subscription != NULL);
    assert(pubsub_subscription->active);
    pubsub_subscription->active = false;
    if(g_active_sub == pubsub_subscription) {
        g_active_sub = NULL;
    }
    g_metrics.pubsub_unsubscribes++;
    free(pubsub_subscription);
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

FuriStatus
    furi_message_queue_put(FuriMessageQueue* instance, const void* msg_ptr, uint32_t timeout) {
    (void)instance;
    (void)timeout;
    const StorageMessage* msg = msg_ptr;

    switch(msg->command) {
    case StorageCommandFileOpen:
    case StorageCommandDirOpen: {
        File* file = (msg->command == StorageCommandFileOpen) ? msg->data->fopen.file :
                                                                msg->data->dopen.file;
        g_metrics.open_ipc_calls++;
        if(g_scenario.busy_count > 0) {
            if(g_scenario.spurious_waits == 0 && !g_scenario.release_on_subscribe) {
                /* Keep busy until wait releases it */
            }
            file->error_id = FSE_ALREADY_OPEN;
            msg->return_data->bool_value = false;
        } else if(g_scenario.fixed_error != FSE_OK) {
            file->error_id = g_scenario.fixed_error;
            msg->return_data->bool_value = false;
        } else if(!g_scenario.exists) {
            file->error_id = FSE_NOT_EXIST;
            msg->return_data->bool_value = false;
        } else {
            g_scenario.is_open = true;
            file->error_id = FSE_OK;
            file->file_id = 1;
            msg->return_data->bool_value = true;
        }
        break;
    }
    case StorageCommandFileClose:
    case StorageCommandDirClose: {
        File* file = msg->data->file.file;
        g_metrics.close_ipc_calls++;
        g_scenario.is_open = false;
        file->error_id = FSE_OK;
        msg->return_data->bool_value = true;
        break;
    }
    default:
        assert(false && "unexpected storage command");
        break;
    }

    return FuriStatusOk;
}

/* ---- Helpers ---- */

static Storage g_storage = {
    .message_queue = (FuriMessageQueue*)1,
    .pubsub = (FuriPubSub*)1,
};

static File make_file(void) {
    File f;
    memset(&f, 0, sizeof(f));
    f.storage = &g_storage;
    f.type = FileTypeClosed;
    return f;
}

/* ---- File open tests ---- */

static void test_file_uncontended_zero_allocs(void) {
    reset_state();
    File file = make_file();

    bool ok = storage_file_open(&file, "/ext/test.txt", FSAM_READ, FSOM_OPEN_EXISTING);
    assert(ok);
    assert(file.error_id == FSE_OK);
    assert(file.type == FileTypeOpenFile);
    assert(g_metrics.open_ipc_calls == 1);
    assert(g_metrics.event_flag_allocs == 0);
    assert(g_metrics.event_flag_frees == 0);
    assert(g_metrics.event_flag_waits == 0);
    assert(g_metrics.pubsub_subscribes == 0);
    assert(g_metrics.pubsub_unsubscribes == 0);
    assert(g_metrics.heap_allocs == 0);

    assert(storage_file_close(&file));
    assert(file.type == FileTypeClosed);
    printf("PASS test_file_uncontended_zero_allocs\n");
}

static void test_file_non_contention_errors_zero_allocs(void) {
    reset_state();
    g_scenario.exists = false;
    File file = make_file();

    bool ok = storage_file_open(&file, "/ext/missing.txt", FSAM_READ, FSOM_OPEN_EXISTING);
    assert(!ok);
    assert(file.error_id == FSE_NOT_EXIST);
    assert(file.type == FileTypeOpenFile);
    assert(g_metrics.open_ipc_calls == 1);
    assert(g_metrics.event_flag_allocs == 0);
    assert(g_metrics.pubsub_subscribes == 0);
    assert(g_metrics.event_flag_waits == 0);
    assert(g_metrics.heap_allocs == 0);

    reset_state();
    g_scenario.fixed_error = FSE_INVALID_NAME;
    file = make_file();
    ok = storage_file_open(&file, "/bad/path", FSAM_READ, FSOM_OPEN_EXISTING);
    assert(!ok);
    assert(file.error_id == FSE_INVALID_NAME);
    assert(g_metrics.open_ipc_calls == 1);
    assert(g_metrics.event_flag_allocs == 0);
    assert(g_metrics.pubsub_subscribes == 0);
    printf("PASS test_file_non_contention_errors_zero_allocs\n");
}

static void test_file_contended_waits_and_recovers(void) {
    reset_state();
    g_scenario.busy_count = 1;
    g_scenario.close_event_type = StorageEventTypeFileClose;
    File file = make_file();

    bool ok = storage_file_open(&file, "/ext/locked.txt", FSAM_READ_WRITE, FSOM_OPEN_EXISTING);
    assert(ok);
    assert(file.error_id == FSE_OK);
    assert(file.type == FileTypeOpenFile);
    assert(g_metrics.open_ipc_calls == 3);
    assert(g_metrics.event_flag_allocs == 1);
    assert(g_metrics.event_flag_frees == 1);
    assert(g_metrics.pubsub_subscribes == 1);
    assert(g_metrics.pubsub_unsubscribes == 1);
    assert(g_metrics.event_flag_waits == 1);
    printf("PASS test_file_contended_waits_and_recovers\n");
}

static void test_file_rapid_release_during_subscribe_window(void) {
    reset_state();
    g_scenario.busy_count = 1;
    g_scenario.release_on_subscribe = true;
    File file = make_file();

    bool ok = storage_file_open(&file, "/ext/race.txt", FSAM_READ_WRITE, FSOM_OPEN_EXISTING);
    assert(ok);
    assert(file.error_id == FSE_OK);
    assert(g_metrics.open_ipc_calls == 2);
    assert(g_metrics.event_flag_allocs == 1);
    assert(g_metrics.event_flag_frees == 1);
    assert(g_metrics.pubsub_subscribes == 1);
    assert(g_metrics.pubsub_unsubscribes == 1);
    assert(g_metrics.event_flag_waits == 0);
    printf("PASS test_file_rapid_release_during_subscribe_window\n");
}

static void test_file_contended_then_not_exist(void) {
    reset_state();
    g_scenario.busy_count = 1;
    g_scenario.release_on_subscribe = true;
    g_scenario.exists = false;
    File file = make_file();

    bool ok = storage_file_open(&file, "/ext/deleted.txt", FSAM_READ, FSOM_OPEN_EXISTING);
    assert(!ok);
    assert(file.error_id == FSE_NOT_EXIST);
    assert(g_metrics.open_ipc_calls == 2);
    assert(g_metrics.event_flag_allocs == 1);
    assert(g_metrics.event_flag_frees == 1);
    assert(g_metrics.pubsub_subscribes == 1);
    assert(g_metrics.pubsub_unsubscribes == 1);
    assert(g_metrics.event_flag_waits == 0);
    printf("PASS test_file_contended_then_not_exist\n");
}

static void test_file_contended_spurious_close_events(void) {
    reset_state();
    g_scenario.busy_count = 1;
    g_scenario.spurious_waits = 2;
    g_scenario.close_event_type = StorageEventTypeFileClose;
    File file = make_file();

    bool ok = storage_file_open(&file, "/ext/spurious.txt", FSAM_READ, FSOM_OPEN_EXISTING);
    assert(ok);
    assert(file.error_id == FSE_OK);
    assert(g_metrics.open_ipc_calls == 5);
    assert(g_metrics.event_flag_waits == 3);
    assert(g_metrics.event_flag_allocs == 1);
    assert(g_metrics.event_flag_frees == 1);
    assert(g_metrics.pubsub_subscribes == 1);
    assert(g_metrics.pubsub_unsubscribes == 1);
    printf("PASS test_file_contended_spurious_close_events\n");
}

/* ---- Dir open tests ---- */

static void test_dir_uncontended_zero_allocs(void) {
    reset_state();
    File file = make_file();

    bool ok = storage_dir_open(&file, "/ext/folder");
    assert(ok);
    assert(file.error_id == FSE_OK);
    assert(file.type == FileTypeOpenDir);
    assert(g_metrics.open_ipc_calls == 1);
    assert(g_metrics.event_flag_allocs == 0);
    assert(g_metrics.event_flag_frees == 0);
    assert(g_metrics.event_flag_waits == 0);
    assert(g_metrics.pubsub_subscribes == 0);
    assert(g_metrics.pubsub_unsubscribes == 0);
    assert(g_metrics.heap_allocs == 0);

    assert(storage_dir_close(&file));
    assert(file.type == FileTypeClosed);
    printf("PASS test_dir_uncontended_zero_allocs\n");
}

static void test_dir_non_contention_errors_zero_allocs(void) {
    reset_state();
    g_scenario.exists = false;
    File file = make_file();

    bool ok = storage_dir_open(&file, "/ext/missing_dir");
    assert(!ok);
    assert(file.error_id == FSE_NOT_EXIST);
    assert(file.type == FileTypeOpenDir);
    assert(g_metrics.open_ipc_calls == 1);
    assert(g_metrics.event_flag_allocs == 0);
    assert(g_metrics.pubsub_subscribes == 0);
    assert(g_metrics.event_flag_waits == 0);
    assert(g_metrics.heap_allocs == 0);
    printf("PASS test_dir_non_contention_errors_zero_allocs\n");
}

static void test_dir_contended_waits_and_recovers(void) {
    reset_state();
    g_scenario.busy_count = 1;
    g_scenario.close_event_type = StorageEventTypeDirClose;
    File file = make_file();

    bool ok = storage_dir_open(&file, "/int");
    assert(ok);
    assert(file.error_id == FSE_OK);
    assert(file.type == FileTypeOpenDir);
    assert(g_metrics.open_ipc_calls == 3);
    assert(g_metrics.event_flag_allocs == 1);
    assert(g_metrics.event_flag_frees == 1);
    assert(g_metrics.pubsub_subscribes == 1);
    assert(g_metrics.pubsub_unsubscribes == 1);
    assert(g_metrics.event_flag_waits == 1);
    printf("PASS test_dir_contended_waits_and_recovers\n");
}

static void test_dir_rapid_release_during_subscribe_window(void) {
    reset_state();
    g_scenario.busy_count = 1;
    g_scenario.release_on_subscribe = true;
    File file = make_file();

    bool ok = storage_dir_open(&file, "/int");
    assert(ok);
    assert(file.error_id == FSE_OK);
    assert(g_metrics.open_ipc_calls == 2);
    assert(g_metrics.event_flag_allocs == 1);
    assert(g_metrics.event_flag_frees == 1);
    assert(g_metrics.pubsub_subscribes == 1);
    assert(g_metrics.pubsub_unsubscribes == 1);
    assert(g_metrics.event_flag_waits == 0);
    printf("PASS test_dir_rapid_release_during_subscribe_window\n");
}

static void test_dir_contended_then_not_exist(void) {
    reset_state();
    g_scenario.busy_count = 1;
    g_scenario.release_on_subscribe = true;
    g_scenario.exists = false;
    File file = make_file();

    bool ok = storage_dir_open(&file, "/ext/removed_dir");
    assert(!ok);
    assert(file.error_id == FSE_NOT_EXIST);
    assert(g_metrics.open_ipc_calls == 2);
    assert(g_metrics.event_flag_allocs == 1);
    assert(g_metrics.event_flag_frees == 1);
    assert(g_metrics.pubsub_subscribes == 1);
    assert(g_metrics.pubsub_unsubscribes == 1);
    assert(g_metrics.event_flag_waits == 0);
    printf("PASS test_dir_contended_then_not_exist\n");
}

/* ---- Microbenchmark ---- */

static uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static void test_uncontended_open_close_benchmark(void) {
    const size_t iters = 100000;
    reset_state();
    File file = make_file();

    uint64_t t0 = now_ns();
    for(size_t i = 0; i < iters; i++) {
        assert(storage_file_open(&file, "/ext/bench.txt", FSAM_READ, FSOM_OPEN_EXISTING));
        assert(storage_file_close(&file));
    }
    uint64_t t1 = now_ns();

    assert(g_metrics.open_ipc_calls == iters);
    assert(g_metrics.close_ipc_calls == iters);
    assert(g_metrics.event_flag_allocs == 0);
    assert(g_metrics.pubsub_subscribes == 0);
    assert(g_metrics.heap_allocs == 0);

    uint64_t t2 = now_ns();
    for(size_t i = 0; i < iters; i++) {
        assert(storage_dir_open(&file, "/ext/bench_dir"));
        assert(storage_dir_close(&file));
    }
    uint64_t t3 = now_ns();

    assert(g_metrics.open_ipc_calls == iters * 2);
    assert(g_metrics.close_ipc_calls == iters * 2);
    assert(g_metrics.event_flag_allocs == 0);
    assert(g_metrics.pubsub_subscribes == 0);
    assert(g_metrics.heap_allocs == 0);

    printf(
        "BENCH %zu uncontended file open/close: %.2f ms (0 event_flag allocs, 0 pubsub subscribes)\n",
        iters,
        (double)(t1 - t0) / 1e6);
    printf(
        "BENCH %zu uncontended dir  open/close: %.2f ms (0 event_flag allocs, 0 pubsub subscribes)\n",
        iters,
        (double)(t3 - t2) / 1e6);
    printf("PASS test_uncontended_open_close_benchmark\n");
}

int main(void) {
    test_file_uncontended_zero_allocs();
    test_file_non_contention_errors_zero_allocs();
    test_file_contended_waits_and_recovers();
    test_file_rapid_release_during_subscribe_window();
    test_file_contended_then_not_exist();
    test_file_contended_spurious_close_events();
    test_dir_uncontended_zero_allocs();
    test_dir_non_contention_errors_zero_allocs();
    test_dir_contended_waits_and_recovers();
    test_dir_rapid_release_during_subscribe_window();
    test_dir_contended_then_not_exist();
    test_uncontended_open_close_benchmark();
    return 0;
}
