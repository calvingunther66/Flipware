#include <furi.h>
#include <storage/storage.h>
#include <storage/storage_i.h>
#include <storage/storage_message.h>
#include <storage/storage_processing.h>
#include <storage/storage_internal_dirname_i.h>
#include <storage/storages/storage_ext.h>

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define MAX_ENTRIES  128
#define MAX_PATH_LEN 256

/* ---- Minimal Furi / HAL / SD stubs ---- */

void* host_tracked_malloc(size_t size) {
    return calloc(1, size);
}

static const char* current_appid = "test_app";
static uint32_t fake_rtc_ts = 1000;

const char* furi_thread_get_appid(FuriThreadId thread_id) {
    (void)thread_id;
    return current_appid;
}

uint32_t furi_hal_rtc_get_timestamp(void) {
    return ++fake_rtc_ts;
}

void furi_pubsub_publish(FuriPubSub* pubsub, void* message) {
    (void)pubsub;
    (void)message;
}

/* ---- In-memory case-insensitive FAT-like mock FS ---- */

typedef struct {
    bool used;
    bool is_dir;
    char path[MAX_PATH_LEN];
} MockEntry;

typedef struct {
    MockEntry entries[MAX_ENTRIES];
    uint32_t stat_calls;
    uint32_t int_dir_stat_calls;
    uint32_t apps_data_stat_calls;
    uint32_t mkdir_calls;
    uint32_t remove_calls;
    uint32_t rename_calls;
    uint32_t file_open_calls;
    uint32_t dir_open_calls;
    FS_Error force_mkdir_error;
} MockFS;

static MockFS mock_fs;

static void mock_fs_reset(void) {
    memset(&mock_fs, 0, sizeof(mock_fs));
    mock_fs.force_mkdir_error = FSE_OK;
}

static void mock_fs_reset_counters(void) {
    mock_fs.stat_calls = 0;
    mock_fs.int_dir_stat_calls = 0;
    mock_fs.apps_data_stat_calls = 0;
    mock_fs.mkdir_calls = 0;
    mock_fs.remove_calls = 0;
    mock_fs.rename_calls = 0;
    mock_fs.file_open_calls = 0;
    mock_fs.dir_open_calls = 0;
}

static size_t trim_trailing_slashes_len(const char* path) {
    size_t len = strlen(path);
    while(len > 1 && path[len - 1] == '/') {
        len--;
    }
    return len;
}

static bool path_ci_eq(const char* a, const char* b) {
    size_t alen = trim_trailing_slashes_len(a);
    size_t blen = trim_trailing_slashes_len(b);
    return (alen == blen) && (strncasecmp(a, b, alen) == 0);
}

static int mock_fs_find(const char* path) {
    for(int i = 0; i < MAX_ENTRIES; i++) {
        if(mock_fs.entries[i].used && path_ci_eq(mock_fs.entries[i].path, path)) {
            return i;
        }
    }
    return -1;
}

static bool mock_fs_add(const char* path, bool is_dir) {
    if(mock_fs_find(path) >= 0) return false;
    for(int i = 0; i < MAX_ENTRIES; i++) {
        if(!mock_fs.entries[i].used) {
            mock_fs.entries[i].used = true;
            mock_fs.entries[i].is_dir = is_dir;
            size_t len = trim_trailing_slashes_len(path);
            assert(len < MAX_PATH_LEN);
            memcpy(mock_fs.entries[i].path, path, len);
            mock_fs.entries[i].path[len] = '\0';
            return true;
        }
    }
    assert(false && "MockFS full");
    return false;
}

static bool mock_fs_has_dir(const char* path) {
    int idx = mock_fs_find(path);
    return idx >= 0 && mock_fs.entries[idx].is_dir;
}

static bool mock_file_open(
    void* ctx,
    File* file,
    const char* path,
    FS_AccessMode access_mode,
    FS_OpenMode open_mode) {
    (void)ctx;
    (void)access_mode;
    mock_fs.file_open_calls++;

    int idx = mock_fs_find(path);
    if(idx < 0) {
        if(open_mode & (FSOM_CREATE_NEW | FSOM_CREATE_ALWAYS | FSOM_OPEN_ALWAYS)) {
            // Check parent directory exists (if not root)
            const char* slash = strrchr(path, '/');
            if(slash != NULL && slash != path) {
                char parent[MAX_PATH_LEN];
                size_t plen = (size_t)(slash - path);
                assert(plen < MAX_PATH_LEN);
                memcpy(parent, path, plen);
                parent[plen] = '\0';
                if(!mock_fs_has_dir(parent)) {
                    file->error_id = FSE_NOT_EXIST;
                    return false;
                }
            }
            mock_fs_add(path, false);
            file->error_id = FSE_OK;
            return true;
        }
        file->error_id = FSE_NOT_EXIST;
        return false;
    }

    if(mock_fs.entries[idx].is_dir) {
        file->error_id = FSE_DENIED;
        return false;
    }
    file->error_id = FSE_OK;
    return true;
}

static bool mock_file_close(void* ctx, File* file) {
    (void)ctx;
    file->error_id = FSE_OK;
    return true;
}

static bool mock_dir_open(void* ctx, File* file, const char* path) {
    (void)ctx;
    mock_fs.dir_open_calls++;
    if(mock_fs_has_dir(path)) {
        file->error_id = FSE_OK;
        return true;
    }
    file->error_id = FSE_NOT_EXIST;
    return false;
}

static bool mock_dir_close(void* ctx, File* file) {
    (void)ctx;
    file->error_id = FSE_OK;
    return true;
}

static FS_Error mock_common_stat(void* ctx, const char* path, FileInfo* fileinfo) {
    (void)ctx;
    mock_fs.stat_calls++;
    if(path_ci_eq(path, "/" STORAGE_INTERNAL_DIR_NAME)) {
        mock_fs.int_dir_stat_calls++;
    } else if(strncasecmp(path, "/apps_data/", strlen("/apps_data/")) == 0) {
        const char* rest = path + strlen("/apps_data/");
        if(strchr(rest, '/') == NULL) {
            mock_fs.apps_data_stat_calls++;
        }
    }

    int idx = mock_fs_find(path);
    if(idx < 0) return FSE_NOT_EXIST;
    if(fileinfo != NULL) {
        fileinfo->size = 0;
        fileinfo->flags = mock_fs.entries[idx].is_dir ? FSF_DIRECTORY : 0;
    }
    return FSE_OK;
}

static FS_Error mock_common_mkdir(void* ctx, const char* path) {
    (void)ctx;
    mock_fs.mkdir_calls++;
    if(mock_fs.force_mkdir_error != FSE_OK) {
        return mock_fs.force_mkdir_error;
    }
    if(mock_fs_find(path) >= 0) {
        return FSE_EXIST;
    }
    mock_fs_add(path, true);
    return FSE_OK;
}

static FS_Error mock_common_remove(void* ctx, const char* path) {
    (void)ctx;
    mock_fs.remove_calls++;
    int idx = mock_fs_find(path);
    if(idx < 0) return FSE_NOT_EXIST;
    mock_fs.entries[idx].used = false;
    return FSE_OK;
}

static FS_Error mock_common_rename(void* ctx, const char* old_path, const char* new_path) {
    (void)ctx;
    mock_fs.rename_calls++;
    int idx = mock_fs_find(old_path);
    if(idx < 0) return FSE_NOT_EXIST;
    size_t len = trim_trailing_slashes_len(new_path);
    assert(len < MAX_PATH_LEN);
    memcpy(mock_fs.entries[idx].path, new_path, len);
    mock_fs.entries[idx].path[len] = '\0';
    return FSE_OK;
}

static FS_Error mock_common_fs_info(
    void* ctx,
    const char* fs_path,
    uint64_t* total_space,
    uint64_t* free_space) {
    (void)ctx;
    (void)fs_path;
    if(total_space) *total_space = 1024 * 1024;
    if(free_space) *free_space = 512 * 1024;
    return FSE_OK;
}

static bool mock_common_equivalent_path(const char* path1, const char* path2) {
    return strcasecmp(path1, path2) == 0;
}

static const FS_Api mock_fs_api = {
    .file =
        {
            .open = mock_file_open,
            .close = mock_file_close,
        },
    .dir =
        {
            .open = mock_dir_open,
            .close = mock_dir_close,
        },
    .common =
        {
            .stat = mock_common_stat,
            .mkdir = mock_common_mkdir,
            .remove = mock_common_remove,
            .rename = mock_common_rename,
            .fs_info = mock_common_fs_info,
            .equivalent_path = mock_common_equivalent_path,
        },
};

/* ---- Mock SD lifecycle functions (mirroring storage_ext.c mount_generation bumps) ---- */

FS_Error sd_mount_card(StorageData* storage, bool notify) {
    (void)notify;
    storage->mount_generation++;
    storage->status = StorageStatusOK;
    return FSE_OK;
}

FS_Error sd_unmount_card(StorageData* storage) {
    storage->mount_generation++;
    storage->status = StorageStatusNotReady;
    return FSE_OK;
}

FS_Error sd_format_card(StorageData* storage) {
    storage->mount_generation++;
    mock_fs_reset();
    storage->status = StorageStatusOK;
    return FSE_OK;
}

FS_Error sd_card_info(StorageData* storage, SDInfo* sd_info) {
    (void)storage;
    memset(sd_info, 0, sizeof(*sd_info));
    return FSE_OK;
}

FS_Error
    storage_process_virtual_init(StorageData* storage, File* image, StorageData* image_storage) {
    (void)storage;
    (void)image;
    (void)image_storage;
    return FSE_NOT_IMPLEMENTED;
}

FS_Error storage_process_virtual_format(StorageData* storage) {
    (void)storage;
    return FSE_NOT_IMPLEMENTED;
}

FS_Error storage_process_virtual_mount(StorageData* storage) {
    (void)storage;
    return FSE_NOT_IMPLEMENTED;
}

FS_Error storage_process_virtual_unmount(StorageData* storage) {
    (void)storage;
    return FSE_NOT_IMPLEMENTED;
}

FS_Error storage_process_virtual_quit(StorageData* storage) {
    (void)storage;
    return FSE_NOT_IMPLEMENTED;
}

/* ---- Storage test harness helpers ---- */

static Storage test_app;

static void harness_init(void) {
    mock_fs_reset();
    memset(&test_app, 0, sizeof(test_app));
    for(uint8_t i = 0; i < STORAGE_COUNT; i++) {
        storage_data_init(&test_app.storage[i]);
    }
    test_app.storage[ST_EXT].fs_api = &mock_fs_api;
    test_app.storage[ST_EXT].status = StorageStatusOK;
    test_app.storage[ST_EXT].mount_generation = 1;
    test_app.alias_cache_generation = 0;
    test_app.int_dir_exists = false;
    test_app.cached_apps_data_appid = furi_string_alloc();
    current_appid = "app_alpha";
}

static void harness_deinit(void) {
    if(test_app.cached_apps_data_appid != NULL) {
        furi_string_free(test_app.cached_apps_data_appid);
        test_app.cached_apps_data_appid = NULL;
    }
    for(uint8_t i = 0; i < STORAGE_COUNT; i++) {
        StorageFileList_clear(test_app.storage[i].files);
    }
}

static bool
    send_file_open(File* file, const char* path, FS_AccessMode access_mode, FS_OpenMode open_mode) {
    FuriApiLock lock = api_lock_alloc_locked();
    SAData data = {
        .fopen =
            {
                .file = file,
                .path = path,
                .access_mode = access_mode,
                .open_mode = open_mode,
                .thread_id = (FuriThreadId)1,
            },
    };
    SAReturn ret = {0};
    StorageMessage msg = {
        .lock = lock,
        .command = StorageCommandFileOpen,
        .data = &data,
        .return_data = &ret,
    };
    storage_process_message(&test_app, &msg);
    api_lock_free(lock);
    return ret.bool_value;
}

static bool send_file_close(File* file) {
    FuriApiLock lock = api_lock_alloc_locked();
    SAData data = {.file = {.file = file}};
    SAReturn ret = {0};
    StorageMessage msg = {
        .lock = lock,
        .command = StorageCommandFileClose,
        .data = &data,
        .return_data = &ret,
    };
    storage_process_message(&test_app, &msg);
    api_lock_free(lock);
    return ret.bool_value;
}

static bool send_dir_open(File* file, const char* path) {
    FuriApiLock lock = api_lock_alloc_locked();
    SAData data = {.dopen = {.file = file, .path = path, .thread_id = (FuriThreadId)1}};
    SAReturn ret = {0};
    StorageMessage msg = {
        .lock = lock,
        .command = StorageCommandDirOpen,
        .data = &data,
        .return_data = &ret,
    };
    storage_process_message(&test_app, &msg);
    api_lock_free(lock);
    return ret.bool_value;
}

static bool send_dir_close(File* file) {
    FuriApiLock lock = api_lock_alloc_locked();
    SAData data = {.file = {.file = file}};
    SAReturn ret = {0};
    StorageMessage msg = {
        .lock = lock,
        .command = StorageCommandDirClose,
        .data = &data,
        .return_data = &ret,
    };
    storage_process_message(&test_app, &msg);
    api_lock_free(lock);
    return ret.bool_value;
}

static FS_Error send_stat(const char* path, FileInfo* info) {
    FuriApiLock lock = api_lock_alloc_locked();
    SAData data = {.cstat = {.path = path, .fileinfo = info, .thread_id = (FuriThreadId)1}};
    SAReturn ret = {0};
    StorageMessage msg = {
        .lock = lock,
        .command = StorageCommandCommonStat,
        .data = &data,
        .return_data = &ret,
    };
    storage_process_message(&test_app, &msg);
    api_lock_free(lock);
    return ret.error_value;
}

static FS_Error send_timestamp(const char* path, uint32_t* ts) {
    FuriApiLock lock = api_lock_alloc_locked();
    SAData data = {.ctimestamp = {.path = path, .timestamp = ts, .thread_id = (FuriThreadId)1}};
    SAReturn ret = {0};
    StorageMessage msg = {
        .lock = lock,
        .command = StorageCommandCommonTimestamp,
        .data = &data,
        .return_data = &ret,
    };
    storage_process_message(&test_app, &msg);
    api_lock_free(lock);
    return ret.error_value;
}

static FS_Error send_remove(const char* path) {
    FuriApiLock lock = api_lock_alloc_locked();
    SAData data = {.path = {.path = path, .thread_id = (FuriThreadId)1}};
    SAReturn ret = {0};
    StorageMessage msg = {
        .lock = lock,
        .command = StorageCommandCommonRemove,
        .data = &data,
        .return_data = &ret,
    };
    storage_process_message(&test_app, &msg);
    api_lock_free(lock);
    return ret.error_value;
}

static FS_Error send_rename(const char* old_path, const char* new_path) {
    FuriApiLock lock = api_lock_alloc_locked();
    SAData data = {.rename = {.old = old_path, .new = new_path, .thread_id = (FuriThreadId)1}};
    SAReturn ret = {0};
    StorageMessage msg = {
        .lock = lock,
        .command = StorageCommandCommonRename,
        .data = &data,
        .return_data = &ret,
    };
    storage_process_message(&test_app, &msg);
    api_lock_free(lock);
    return ret.error_value;
}

static FS_Error send_mkdir(const char* path) {
    FuriApiLock lock = api_lock_alloc_locked();
    SAData data = {.path = {.path = path, .thread_id = (FuriThreadId)1}};
    SAReturn ret = {0};
    StorageMessage msg = {
        .lock = lock,
        .command = StorageCommandCommonMkDir,
        .data = &data,
        .return_data = &ret,
    };
    storage_process_message(&test_app, &msg);
    api_lock_free(lock);
    return ret.error_value;
}

static FS_Error send_fs_info(const char* path) {
    uint64_t total = 0, free_sp = 0;
    FuriApiLock lock = api_lock_alloc_locked();
    SAData data = {
        .cfsinfo =
            {
                .fs_path = path,
                .total_space = &total,
                .free_space = &free_sp,
                .thread_id = (FuriThreadId)1,
            },
    };
    SAReturn ret = {0};
    StorageMessage msg = {
        .lock = lock,
        .command = StorageCommandCommonFSInfo,
        .data = &data,
        .return_data = &ret,
    };
    storage_process_message(&test_app, &msg);
    api_lock_free(lock);
    return ret.error_value;
}

static void send_resolve_path(FuriString* path) {
    FuriApiLock lock = api_lock_alloc_locked();
    SAData data = {.cresolvepath = {.path = path, .thread_id = (FuriThreadId)1}};
    SAReturn ret = {0};
    StorageMessage msg = {
        .lock = lock,
        .command = StorageCommandCommonResolvePath,
        .data = &data,
        .return_data = &ret,
    };
    storage_process_message(&test_app, &msg);
    api_lock_free(lock);
}

static bool send_equivalent_path(const char* path1, const char* path2, bool check_subdir) {
    FuriApiLock lock = api_lock_alloc_locked();
    SAData data = {
        .cequivpath =
            {
                .path1 = path1,
                .path2 = path2,
                .check_subdir = check_subdir,
                .thread_id = (FuriThreadId)1,
            },
    };
    SAReturn ret = {0};
    StorageMessage msg = {
        .lock = lock,
        .command = StorageCommandCommonEquivalentPath,
        .data = &data,
        .return_data = &ret,
    };
    storage_process_message(&test_app, &msg);
    api_lock_free(lock);
    return ret.bool_value;
}

static FS_Error send_sd_command(StorageCommand cmd) {
    FuriApiLock lock = api_lock_alloc_locked();
    SAData data = {0};
    SAReturn ret = {0};
    StorageMessage msg = {
        .lock = lock,
        .command = cmd,
        .data = &data,
        .return_data = &ret,
    };
    storage_process_message(&test_app, &msg);
    api_lock_free(lock);
    return ret.error_value;
}

/* ---- Tests ---- */

static void test_readonly_commands_skip_int_and_data_dir_checks(void) {
    harness_init();

    uint32_t ts = 0;
    assert(send_timestamp("/int/test.bin", &ts) == FSE_OK);
    assert(send_fs_info("/int") == FSE_OK);
    assert(send_equivalent_path("/int/a", "/ext/.int/A", false) == true);
    assert(send_rename("/int/missing1", "/int/missing2") == FSE_NOT_EXIST);
    assert(send_remove("/int/missing1") == FSE_NOT_EXIST);
    assert(send_stat("/int/missing1", NULL) == FSE_NOT_EXIST);

    // Only the explicit stat("/int/missing1") should have invoked common.stat, NEVER "/.int"
    assert(mock_fs.int_dir_stat_calls == 0);
    assert(mock_fs.stat_calls == 1);
    assert(mock_fs.mkdir_calls == 0);
    assert(!mock_fs_has_dir("/.int"));
    assert(!test_app.int_dir_exists);

    mock_fs_reset_counters();
    assert(send_timestamp("/data/cfg", &ts) == FSE_OK);
    assert(send_fs_info("/data") == FSE_OK);
    assert(send_equivalent_path("/data/a", "/ext/apps_data/app_alpha/A", false) == true);
    assert(send_rename("/data/missing1", "/data/missing2") == FSE_NOT_EXIST);
    assert(send_remove("/data/missing1") == FSE_NOT_EXIST);
    assert(send_stat("/data/missing1", NULL) == FSE_NOT_EXIST);

    assert(mock_fs.apps_data_stat_calls == 0);
    assert(mock_fs.stat_calls == 1);
    assert(mock_fs.mkdir_calls == 0);
    assert(!mock_fs_has_dir("/apps_data/app_alpha"));
    assert(furi_string_empty(test_app.cached_apps_data_appid));

    harness_deinit();
    puts("PASS: read-only commands skip /int and /data alias dir checks");
}

static void test_int_and_data_caching_and_repeated_ops(void) {
    harness_init();

    // First create_folders=true call on /int creates /.int and caches it
    File f = {0};
    assert(send_file_open(&f, "/int/item.txt", FSAM_WRITE, FSOM_CREATE_ALWAYS));
    assert(send_file_close(&f));
    assert(mock_fs.int_dir_stat_calls == 1);
    assert(mock_fs.mkdir_calls == 1);
    assert(mock_fs_has_dir("/.int"));
    assert(test_app.int_dir_exists);

    // Repeated /int operations should perform ZERO /.int stat or mkdir calls
    mock_fs_reset_counters();
    for(int i = 0; i < 10; i++) {
        assert(send_file_open(&f, "/int/item.txt", FSAM_READ, FSOM_OPEN_EXISTING));
        assert(send_file_close(&f));
        assert(send_dir_open(&f, "/int"));
        assert(send_dir_close(&f));
        assert(send_stat("/int/item.txt", NULL) == FSE_OK);
        assert(send_equivalent_path("/int/item.txt", "/ext/.int/ITEM.TXT", false));
        FuriString* resolved = furi_string_alloc_set("/int/item.txt");
        send_resolve_path(resolved);
        assert(furi_string_equal_str(resolved, "/ext/.int/item.txt"));
        furi_string_free(resolved);
    }
    assert(mock_fs.int_dir_stat_calls == 0);
    assert(mock_fs.mkdir_calls == 0);
    // Only the 10 explicit send_stat("/int/item.txt") calls should hit stat
    assert(mock_fs.stat_calls == 10);

    // First create_folders=true call on /data creates /apps_data and /apps_data/app_alpha
    mock_fs_reset_counters();
    assert(send_file_open(&f, "/data/cfg.txt", FSAM_WRITE, FSOM_CREATE_ALWAYS));
    assert(send_file_close(&f));
    assert(mock_fs.apps_data_stat_calls == 1);
    assert(mock_fs.mkdir_calls == 2); // /apps_data and /apps_data/app_alpha
    assert(furi_string_equal_str(test_app.cached_apps_data_appid, "app_alpha"));

    // Repeated /data calls for same appid perform ZERO alias stat or mkdir calls
    mock_fs_reset_counters();
    for(int i = 0; i < 10; i++) {
        assert(send_file_open(&f, "/data/cfg.txt", FSAM_READ, FSOM_OPEN_EXISTING));
        assert(send_file_close(&f));
        assert(send_dir_open(&f, "/data"));
        assert(send_dir_close(&f));
        assert(send_stat("/data/cfg.txt", NULL) == FSE_OK);
        assert(send_equivalent_path("/data/cfg.txt", "/ext/apps_data/app_alpha/CFG.TXT", false));
        FuriString* resolved = furi_string_alloc_set("/data/cfg.txt");
        send_resolve_path(resolved);
        assert(furi_string_equal_str(resolved, "/ext/apps_data/app_alpha/cfg.txt"));
        furi_string_free(resolved);
    }
    assert(mock_fs.apps_data_stat_calls == 0);
    assert(mock_fs.mkdir_calls == 0);
    assert(mock_fs.stat_calls == 10);

    // Switching appid misses cache once, then caches new appid
    current_appid = "app_beta";
    mock_fs_reset_counters();
    assert(send_file_open(&f, "/data/beta.txt", FSAM_WRITE, FSOM_CREATE_ALWAYS));
    assert(send_file_close(&f));
    assert(mock_fs.apps_data_stat_calls == 1);
    assert(furi_string_equal_str(test_app.cached_apps_data_appid, "app_beta"));

    mock_fs_reset_counters();
    assert(send_file_open(&f, "/data/beta.txt", FSAM_READ, FSOM_OPEN_EXISTING));
    assert(send_file_close(&f));
    assert(mock_fs.apps_data_stat_calls == 0);

    harness_deinit();
    puts("PASS: repeated /int and /data operations hit cache with zero redundant stats");
}

static void test_failure_does_not_poison_cache(void) {
    harness_init();

    // Case 1: SD not ready -> do not cache
    test_app.storage[ST_EXT].status = StorageStatusNotReady;
    FuriString* p = furi_string_alloc_set("/int/a");
    send_resolve_path(p);
    assert(furi_string_equal_str(p, "/ext/.int/a"));
    assert(!test_app.int_dir_exists);
    furi_string_set_str(p, "/data/a");
    send_resolve_path(p);
    assert(furi_string_equal_str(p, "/ext/apps_data/app_alpha/a"));
    assert(furi_string_empty(test_app.cached_apps_data_appid));
    assert(mock_fs.stat_calls == 0);
    assert(mock_fs.mkdir_calls == 0);

    // Case 2: SD ready, but mkdir fails (disk full / denied) -> do not cache
    test_app.storage[ST_EXT].status = StorageStatusOK;
    mock_fs.force_mkdir_error = FSE_DENIED;
    furi_string_set_str(p, "/int/a");
    send_resolve_path(p);
    assert(!test_app.int_dir_exists);
    furi_string_set_str(p, "/data/a");
    send_resolve_path(p);
    assert(furi_string_empty(test_app.cached_apps_data_appid));

    // Once error clears, next call retries cleanly and caches
    mock_fs.force_mkdir_error = FSE_OK;
    furi_string_set_str(p, "/int/a");
    send_resolve_path(p);
    assert(test_app.int_dir_exists);
    assert(mock_fs_has_dir("/.int"));

    furi_string_set_str(p, "/data/a");
    send_resolve_path(p);
    assert(furi_string_equal_str(test_app.cached_apps_data_appid, "app_alpha"));
    assert(mock_fs_has_dir("/apps_data/app_alpha"));

    furi_string_free(p);
    harness_deinit();
    puts("PASS: failed stat/mkdir does not cache positive existence");
}

static void test_invalidation_on_remove_and_rename(void) {
    harness_init();

    // Populate both caches
    FuriString* p = furi_string_alloc_set("/int/f");
    send_resolve_path(p);
    furi_string_set_str(p, "/data/f");
    send_resolve_path(p);
    assert(test_app.int_dir_exists);
    assert(furi_string_equal_str(test_app.cached_apps_data_appid, "app_alpha"));

    // Removing unrelated child file does NOT invalidate directory caches
    File f = {0};
    assert(send_file_open(&f, "/int/sub.txt", FSAM_WRITE, FSOM_CREATE_ALWAYS));
    assert(send_file_close(&f));
    assert(send_remove("/ext/.int/sub.txt") == FSE_OK);
    assert(test_app.int_dir_exists);

    assert(send_file_open(&f, "/data/sub.txt", FSAM_WRITE, FSOM_CREATE_ALWAYS));
    assert(send_file_close(&f));
    assert(send_remove("/ext/apps_data/app_alpha/sub.txt") == FSE_OK);
    assert(furi_string_equal_str(test_app.cached_apps_data_appid, "app_alpha"));

    // Remove /ext/.INT/// (case-insensitive + trailing slashes) -> invalidates int_dir_exists
    assert(send_remove("/ext/.INT///") == FSE_OK);
    assert(!test_app.int_dir_exists);
    assert(!mock_fs_has_dir("/.int"));

    // Next /int create_folders=true recreates /.int
    mock_fs_reset_counters();
    furi_string_set_str(p, "/int/f2");
    send_resolve_path(p);
    assert(mock_fs.int_dir_stat_calls == 1);
    assert(mock_fs.mkdir_calls == 1);
    assert(test_app.int_dir_exists);

    // Rename /ext/.Int/ -> /ext/.int_moved invalidates int_dir_exists
    assert(send_rename("/ext/.Int/", "/ext/.int_moved") == FSE_OK);
    assert(!test_app.int_dir_exists);
    mock_fs_reset_counters();
    furi_string_set_str(p, "/int/f3");
    send_resolve_path(p);
    assert(mock_fs.int_dir_stat_calls == 1);
    assert(mock_fs.mkdir_calls == 1);
    assert(test_app.int_dir_exists);

    // Remove /ext/APPS_DATA/APP_ALPHA// invalidates cached_apps_data_appid
    assert(send_remove("/ext/APPS_DATA/APP_ALPHA//") == FSE_OK);
    assert(furi_string_empty(test_app.cached_apps_data_appid));
    mock_fs_reset_counters();
    furi_string_set_str(p, "/data/f2");
    send_resolve_path(p);
    assert(mock_fs.apps_data_stat_calls == 1);
    assert(furi_string_equal_str(test_app.cached_apps_data_appid, "app_alpha"));

    // Rename /ext/Apps_Data/app_alpha/ invalidates cached_apps_data_appid
    assert(send_rename("/ext/Apps_Data/app_alpha/", "/ext/apps_data/app_alpha_bak") == FSE_OK);
    assert(furi_string_empty(test_app.cached_apps_data_appid));
    mock_fs_reset_counters();
    furi_string_set_str(p, "/data/f3");
    send_resolve_path(p);
    assert(mock_fs.apps_data_stat_calls == 1);
    assert(furi_string_equal_str(test_app.cached_apps_data_appid, "app_alpha"));

    // Remove /ext/APPS_DATA/ (parent dir) invalidates cached_apps_data_appid
    // First remove the renamed/child entries so /apps_data can be recreated cleanly
    assert(send_remove("/ext/apps_data/app_alpha_bak") == FSE_OK);
    // Remove /ext/apps_data/app_alpha directly from mock FS? No, keep app_alpha cached and test removing /ext/APPS_DATA/ directly:
    assert(send_remove("/ext/APPS_DATA/") == FSE_OK);
    assert(furi_string_empty(test_app.cached_apps_data_appid));
    assert(send_remove("/ext/apps_data/app_alpha") == FSE_OK);

    // Repopulate and rename /ext/apps_data/// -> invalidates cached_apps_data_appid
    furi_string_set_str(p, "/data/f4");
    send_resolve_path(p);
    assert(furi_string_equal_str(test_app.cached_apps_data_appid, "app_alpha"));
    assert(send_rename("/ext/apps_data///", "/ext/apps_data_bak") == FSE_OK);
    assert(furi_string_empty(test_app.cached_apps_data_appid));

    furi_string_free(p);
    harness_deinit();
    puts("PASS: remove and rename invalidation handles case-insensitivity and trailing slashes");
}

static void test_invalidation_on_unmount_remount_and_format(void) {
    harness_init();

    FuriString* p = furi_string_alloc_set("/int/x");
    send_resolve_path(p);
    furi_string_set_str(p, "/data/x");
    send_resolve_path(p);
    assert(test_app.int_dir_exists);
    assert(furi_string_equal_str(test_app.cached_apps_data_appid, "app_alpha"));
    const uint32_t gen_before = test_app.storage[ST_EXT].mount_generation;

    // Unmount and remount via IPC commands
    assert(send_sd_command(StorageCommandSDUnmount) == FSE_OK);
    assert(test_app.storage[ST_EXT].mount_generation == gen_before + 1);
    assert(send_sd_command(StorageCommandSDMount) == FSE_OK);
    assert(test_app.storage[ST_EXT].mount_generation == gen_before + 2);

    // First calls after remount must re-stat once, then hit cache again
    mock_fs_reset_counters();
    furi_string_set_str(p, "/int/x");
    send_resolve_path(p);
    assert(mock_fs.int_dir_stat_calls == 1);
    assert(mock_fs.mkdir_calls == 0); // already existed on card
    assert(test_app.int_dir_exists);

    furi_string_set_str(p, "/data/x");
    send_resolve_path(p);
    assert(mock_fs.apps_data_stat_calls == 1);
    assert(mock_fs.mkdir_calls == 0);
    assert(furi_string_equal_str(test_app.cached_apps_data_appid, "app_alpha"));

    // Format wipes card and bumps mount_generation -> must re-stat and recreate
    const uint32_t gen_pre_fmt = test_app.storage[ST_EXT].mount_generation;
    assert(send_sd_command(StorageCommandSDFormat) == FSE_OK);
    assert(test_app.storage[ST_EXT].mount_generation == gen_pre_fmt + 1);

    mock_fs_reset_counters();
    furi_string_set_str(p, "/int/x");
    send_resolve_path(p);
    assert(mock_fs.int_dir_stat_calls == 1);
    assert(mock_fs.mkdir_calls == 1);
    assert(mock_fs_has_dir("/.int"));

    furi_string_set_str(p, "/data/x");
    send_resolve_path(p);
    assert(mock_fs.apps_data_stat_calls == 1);
    assert(mock_fs.mkdir_calls == 3); // +2 for /apps_data and /apps_data/app_alpha
    assert(mock_fs_has_dir("/apps_data/app_alpha"));

    // Hot-plug tick simulation (sd_unmount_card + sd_mount_card without IPC)
    sd_unmount_card(&test_app.storage[ST_EXT]);
    sd_mount_card(&test_app.storage[ST_EXT], false);
    mock_fs_reset_counters();
    furi_string_set_str(p, "/int/x");
    send_resolve_path(p);
    assert(mock_fs.int_dir_stat_calls == 1);
    assert(send_mkdir("/int/subdir") == FSE_OK);
    assert(mock_fs.int_dir_stat_calls == 1); // still 1: cached for this mount

    furi_string_free(p);
    harness_deinit();
    puts("PASS: unmount, remount, format, and hot-plug ticks invalidate alias cache");
}

static void test_stat_count_verification(void) {
    harness_init();

    // Workload: 10 iterations of:
    //  - /int file open+close (create_folders=true)
    //  - /int stat (create_folders=false)
    //  - /int rename round-trip (create_folders=false, 2 alias calls each)
    //  - /int equivalent_path (create_folders=false, 2 alias calls)
    //  - /data file open+close (create_folders=true)
    //  - /data stat (create_folders=false)
    //  - /data rename round-trip (create_folders=false)
    //  - /data equivalent_path (create_folders=false)
    //
    // Baseline (before this change):
    //   Each iteration would run:
    //     /int open: 1 alias stat
    //     /int stat: 1 alias stat (+ 1 target stat)
    //     /int rename (a->b, b->a): 4 alias stats
    //     /int equiv: 2 alias stats
    //     /data open: 1 alias stat
    //   Total redundant alias f_stat calls across 10 iterations = 90 (vs 2 after).
    const int iterations = 10;
    File f = {0};

    assert(send_file_open(&f, "/int/bench.bin", FSAM_WRITE, FSOM_CREATE_ALWAYS));
    assert(send_file_close(&f));
    assert(send_file_open(&f, "/data/bench.bin", FSAM_WRITE, FSOM_CREATE_ALWAYS));
    assert(send_file_close(&f));

    // After initial mount-scoped creation: exactly 1 /.int stat and 1 /apps_data/<appid> stat
    assert(mock_fs.int_dir_stat_calls == 1);
    assert(mock_fs.apps_data_stat_calls == 1);

    mock_fs_reset_counters();
    for(int i = 0; i < iterations; i++) {
        assert(send_file_open(&f, "/int/bench.bin", FSAM_READ, FSOM_OPEN_EXISTING));
        assert(send_file_close(&f));
        assert(send_stat("/int/bench.bin", NULL) == FSE_OK);
        assert(send_rename("/int/bench.bin", "/int/bench2.bin") == FSE_OK);
        assert(send_rename("/int/bench2.bin", "/int/bench.bin") == FSE_OK);
        assert(send_equivalent_path("/int/bench.bin", "/int/BENCH.BIN", false));

        assert(send_file_open(&f, "/data/bench.bin", FSAM_READ, FSOM_OPEN_EXISTING));
        assert(send_file_close(&f));
        assert(send_stat("/data/bench.bin", NULL) == FSE_OK);
        assert(send_rename("/data/bench.bin", "/data/bench2.bin") == FSE_OK);
        assert(send_rename("/data/bench2.bin", "/data/bench.bin") == FSE_OK);
        assert(send_equivalent_path("/data/bench.bin", "/data/BENCH.BIN", false));
    }

    assert(mock_fs.int_dir_stat_calls == 0);
    assert(mock_fs.apps_data_stat_calls == 0);
    // Only the 2 * iterations explicit send_stat() calls should execute
    assert(mock_fs.stat_calls == (uint32_t)(2 * iterations));

    printf(
        "PASS: stat-count verification (%d iterations: baseline 90 alias f_stat -> 0 post-warm, %u total explicit stats)\n",
        iterations,
        mock_fs.stat_calls);

    harness_deinit();
}

int main(void) {
    test_readonly_commands_skip_int_and_data_dir_checks();
    test_int_and_data_caching_and_repeated_ops();
    test_failure_does_not_poison_cache();
    test_invalidation_on_remove_and_rename();
    test_invalidation_on_unmount_remount_and_format();
    test_stat_count_verification();
    return 0;
}
