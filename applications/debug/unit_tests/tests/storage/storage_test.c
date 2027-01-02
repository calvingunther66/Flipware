#include "../test.h" // IWYU pragma: keep
#include <furi.h>
#include <strings.h>
#include <storage/storage.h>

// DO NOT USE THIS IN PRODUCTION CODE
// This is a hack to access internal storage functions and definitions
#include <storage/storage_i.h>
#include <storage/storage_internal_dirname_i.h>

#define UNIT_TESTS_RESOURCES_PATH(path) EXT_PATH("unit_tests/" path)
#define UNIT_TESTS_PATH(path)           EXT_PATH(".tmp/unit_tests/" path)

#define STORAGE_LOCKED_FILE UNIT_TESTS_PATH("locked_file.test")
#define STORAGE_LOCKED_DIR  STORAGE_INT_PATH_PREFIX

#define STORAGE_TEST_DIR UNIT_TESTS_PATH("test_dir")

static bool storage_file_create(Storage* storage, const char* path, const char* data) {
    File* file = storage_file_alloc(storage);
    bool result = false;
    do {
        if(!storage_file_open(file, path, FSAM_WRITE, FSOM_CREATE_NEW)) {
            break;
        }

        if(storage_file_write(file, data, strlen(data)) != strlen(data)) {
            break;
        }

        if(!storage_file_close(file)) {
            break;
        }

        result = true;
    } while(0);

    storage_file_free(file);
    return result;
}

static void storage_file_open_lock_setup(void) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    File* file = storage_file_alloc(storage);
    storage_simply_remove(storage, STORAGE_LOCKED_FILE);
    mu_check(storage_file_open(file, STORAGE_LOCKED_FILE, FSAM_WRITE, FSOM_CREATE_NEW));
    mu_check(storage_file_write(file, "0123", 4) == 4);
    mu_check(storage_file_close(file));
    storage_file_free(file);
    furi_record_close(RECORD_STORAGE);
}

static void storage_file_open_lock_teardown(void) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    mu_check(storage_simply_remove(storage, STORAGE_LOCKED_FILE));
    furi_record_close(RECORD_STORAGE);
}

static int32_t storage_file_locker(void* ctx) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    FuriSemaphore* semaphore = ctx;
    File* file = storage_file_alloc(storage);
    furi_check(storage_file_open(file, STORAGE_LOCKED_FILE, FSAM_READ_WRITE, FSOM_OPEN_EXISTING));
    furi_semaphore_release(semaphore);
    furi_delay_ms(1000);

    furi_check(storage_file_close(file));
    furi_record_close(RECORD_STORAGE);
    storage_file_free(file);
    return 0;
}

MU_TEST(storage_file_open_lock) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    bool result = false;
    FuriSemaphore* semaphore = furi_semaphore_alloc(1, 0);
    File* file = storage_file_alloc(storage);

    // file_locker thread start
    FuriThread* locker_thread =
        furi_thread_alloc_ex("StorageFileLocker", 2048, storage_file_locker, semaphore);
    furi_thread_start(locker_thread);

    // wait for file lock
    furi_semaphore_acquire(semaphore, FuriWaitForever);
    furi_semaphore_free(semaphore);

    result = storage_file_open(file, STORAGE_LOCKED_FILE, FSAM_READ_WRITE, FSOM_OPEN_EXISTING);
    storage_file_close(file);

    // file_locker thread stop
    mu_check(furi_thread_join(locker_thread));
    furi_thread_free(locker_thread);

    // clean data
    storage_file_free(file);
    furi_record_close(RECORD_STORAGE);

    mu_assert(result, "cannot open locked file");
}

MU_TEST(storage_file_open_close) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    File* file;

    file = storage_file_alloc(storage);
    mu_check(storage_file_open(file, STORAGE_LOCKED_FILE, FSAM_READ_WRITE, FSOM_OPEN_EXISTING));
    storage_file_close(file);
    storage_file_free(file);

    for(size_t i = 0; i < 10; i++) {
        file = storage_file_alloc(storage);
        mu_check(
            storage_file_open(file, STORAGE_LOCKED_FILE, FSAM_READ_WRITE, FSOM_OPEN_EXISTING));
        storage_file_free(file);
    }

    furi_record_close(RECORD_STORAGE);
}

static bool storage_file_read_write_test(File* file, uint8_t* data, size_t test_size) {
    const char* filename = UNIT_TESTS_PATH("storage_chunk.test");

    // fill with pattern
    for(size_t i = 0; i < test_size; i++) {
        data[i] = (i % 113);
    }

    bool result = false;
    do {
        if(!storage_file_open(file, filename, FSAM_WRITE, FSOM_CREATE_ALWAYS)) break;
        if(test_size != storage_file_write(file, data, test_size)) break;
        storage_file_close(file);

        // reset data
        memset(data, 0, test_size);

        if(!storage_file_open(file, filename, FSAM_READ, FSOM_OPEN_EXISTING)) break;
        if(test_size != storage_file_read(file, data, test_size)) break;
        storage_file_close(file);

        // check that data is correct
        for(size_t i = 0; i < test_size; i++) {
            if(data[i] != (i % 113)) {
                break;
            }
        }

        result = true;
    } while(false);

    return result;
}

MU_TEST(storage_file_read_write_64k) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    File* file = storage_file_alloc(storage);

    size_t size_1k = 1024;
    size_t size_64k = size_1k + size_1k * 63;
    size_t size_65k = size_64k + size_1k;
    size_t size_max = size_65k + 8;

    size_t max_ram_block = memmgr_heap_get_max_free_block();

    if(max_ram_block < size_max) {
        mu_warn("Not enough RAM for >64k block test");
    } else {
        uint8_t* data = malloc(size_max);
        mu_check(storage_file_read_write_test(file, data, size_1k));
        mu_check(storage_file_read_write_test(file, data, size_64k));
        mu_check(storage_file_read_write_test(file, data, size_65k));
        mu_check(storage_file_read_write_test(file, data, size_max));
        free(data);
    }

    storage_file_free(file);
    furi_record_close(RECORD_STORAGE);
}

typedef struct {
    FuriSemaphore* locked;
    FuriSemaphore* next;
    size_t iterations;
} StorageRapidLockCtx;

static int32_t storage_file_rapid_locker(void* ctx) {
    StorageRapidLockCtx* lock_ctx = ctx;
    Storage* storage = furi_record_open(RECORD_STORAGE);
    File* file = storage_file_alloc(storage);

    for(size_t i = 0; i < lock_ctx->iterations; i++) {
        furi_check(
            storage_file_open(file, STORAGE_LOCKED_FILE, FSAM_READ_WRITE, FSOM_OPEN_EXISTING));
        furi_semaphore_release(lock_ctx->locked);
        furi_check(storage_file_close(file));
        furi_semaphore_acquire(lock_ctx->next, FuriWaitForever);
    }

    storage_file_free(file);
    furi_record_close(RECORD_STORAGE);
    return 0;
}

MU_TEST(storage_file_open_not_exist) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    File* file = storage_file_alloc(storage);

    mu_check(!storage_file_open(
        file, UNIT_TESTS_PATH("does_not_exist.test"), FSAM_READ, FSOM_OPEN_EXISTING));
    mu_assert_int_eq(FSE_NOT_EXIST, storage_file_get_error(file));

    storage_file_free(file);
    furi_record_close(RECORD_STORAGE);
}

MU_TEST(storage_file_open_rapid_unlock) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    File* file = storage_file_alloc(storage);
    StorageRapidLockCtx lock_ctx = {
        .locked = furi_semaphore_alloc(1, 0),
        .next = furi_semaphore_alloc(1, 0),
        .iterations = 20,
    };

    FuriThread* locker_thread =
        furi_thread_alloc_ex("StorageFileRapidLocker", 2048, storage_file_rapid_locker, &lock_ctx);
    furi_thread_start(locker_thread);

    for(size_t i = 0; i < lock_ctx.iterations; i++) {
        furi_semaphore_acquire(lock_ctx.locked, FuriWaitForever);
        bool result =
            storage_file_open(file, STORAGE_LOCKED_FILE, FSAM_READ_WRITE, FSOM_OPEN_EXISTING);
        mu_assert(result, "cannot open rapidly unlocked file");
        mu_check(storage_file_close(file));
        furi_semaphore_release(lock_ctx.next);
    }

    mu_check(furi_thread_join(locker_thread));
    furi_thread_free(locker_thread);
    furi_semaphore_free(lock_ctx.locked);
    furi_semaphore_free(lock_ctx.next);
    storage_file_free(file);
    furi_record_close(RECORD_STORAGE);
}

MU_TEST_SUITE(storage_file) {
    storage_file_open_lock_setup();
    MU_RUN_TEST(storage_file_open_close);
    MU_RUN_TEST(storage_file_open_lock);
    MU_RUN_TEST(storage_file_open_not_exist);
    MU_RUN_TEST(storage_file_open_rapid_unlock);
    storage_file_open_lock_teardown();
}

MU_TEST_SUITE(storage_file_64k) {
    MU_RUN_TEST(storage_file_read_write_64k);
}

MU_TEST(storage_dir_open_close) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    File* file;

    file = storage_file_alloc(storage);
    mu_check(storage_dir_open(file, STORAGE_LOCKED_DIR));
    storage_dir_close(file);
    storage_file_free(file);

    for(size_t i = 0; i < 10; i++) {
        file = storage_file_alloc(storage);
        mu_check(storage_dir_open(file, STORAGE_LOCKED_DIR));
        storage_file_free(file);
    }

    furi_record_close(RECORD_STORAGE);
}

static int32_t storage_dir_locker(void* ctx) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    FuriSemaphore* semaphore = ctx;
    File* file = storage_file_alloc(storage);
    furi_check(storage_dir_open(file, STORAGE_LOCKED_DIR));
    furi_semaphore_release(semaphore);
    furi_delay_ms(100);

    furi_check(storage_dir_close(file));
    furi_record_close(RECORD_STORAGE);
    storage_file_free(file);
    return 0;
}

MU_TEST(storage_dir_open_lock) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    bool result = false;
    FuriSemaphore* semaphore = furi_semaphore_alloc(1, 0);
    File* file = storage_file_alloc(storage);

    // file_locker thread start
    FuriThread* locker_thread =
        furi_thread_alloc_ex("StorageDirLocker", 2048, storage_dir_locker, semaphore);
    furi_thread_start(locker_thread);

    // wait for dir lock
    furi_semaphore_acquire(semaphore, FuriWaitForever);
    furi_semaphore_free(semaphore);

    result = storage_dir_open(file, STORAGE_LOCKED_DIR);
    storage_dir_close(file);

    // file_locker thread stop
    mu_check(furi_thread_join(locker_thread));
    furi_thread_free(locker_thread);

    // clean data
    storage_file_free(file);
    furi_record_close(RECORD_STORAGE);

    mu_assert(result, "cannot open locked dir");
}

MU_TEST(storage_dir_exists_test) {
    Storage* storage = furi_record_open(RECORD_STORAGE);

    mu_check(!storage_dir_exists(storage, STORAGE_TEST_DIR));
    mu_assert_int_eq(FSE_OK, storage_common_mkdir(storage, STORAGE_TEST_DIR));
    mu_check(storage_dir_exists(storage, STORAGE_TEST_DIR));
    mu_assert_int_eq(FSE_OK, storage_common_remove(storage, STORAGE_TEST_DIR));

    furi_record_close(RECORD_STORAGE);
}

#define STORAGE_DIR_SEEK_TEST_DIR   UNIT_TESTS_PATH("dir_seek_test")
#define STORAGE_DIR_SEEK_TEST_FILES 36
#define STORAGE_DIR_SEEK_TEST_DIRS  2
#define STORAGE_DIR_SEEK_TEST_TOTAL (STORAGE_DIR_SEEK_TEST_FILES + STORAGE_DIR_SEEK_TEST_DIRS - 3)

MU_TEST(storage_dir_tell_seek) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    storage_simply_remove_recursive(storage, STORAGE_DIR_SEEK_TEST_DIR);
    mu_assert_int_eq(FSE_OK, storage_common_mkdir(storage, STORAGE_DIR_SEEK_TEST_DIR));

    FuriString* path = furi_string_alloc();
    for(size_t i = 0; i < STORAGE_DIR_SEEK_TEST_FILES; i++) {
        if(i % 2 == 0) {
            furi_string_printf(path, "%s/f%02zu.txt", STORAGE_DIR_SEEK_TEST_DIR, i);
        } else {
            furi_string_printf(
                path, "%s/long_filename_entry_%02zu_dir_seek.txt", STORAGE_DIR_SEEK_TEST_DIR, i);
        }
        mu_check(storage_file_create(storage, furi_string_get_cstr(path), "x"));
    }
    for(size_t i = 0; i < STORAGE_DIR_SEEK_TEST_DIRS; i++) {
        furi_string_printf(path, "%s/subdir_%02zu", STORAGE_DIR_SEEK_TEST_DIR, i);
        mu_assert_int_eq(FSE_OK, storage_common_mkdir(storage, furi_string_get_cstr(path)));
    }
    // Remove a few entries to create deleted directory slots
    const size_t removed[] = {3, 14, 27};
    for(size_t i = 0; i < COUNT_OF(removed); i++) {
        if(removed[i] % 2 == 0) {
            furi_string_printf(path, "%s/f%02zu.txt", STORAGE_DIR_SEEK_TEST_DIR, removed[i]);
        } else {
            furi_string_printf(
                path,
                "%s/long_filename_entry_%02zu_dir_seek.txt",
                STORAGE_DIR_SEEK_TEST_DIR,
                removed[i]);
        }
        mu_assert_int_eq(FSE_OK, storage_common_remove(storage, furi_string_get_cstr(path)));
    }
    furi_string_free(path);

    uint32_t offsets[STORAGE_DIR_SEEK_TEST_TOTAL];
    bool is_dirs[STORAGE_DIR_SEEK_TEST_TOTAL];
    FuriString* names[STORAGE_DIR_SEEK_TEST_TOTAL];
    for(size_t i = 0; i < STORAGE_DIR_SEEK_TEST_TOTAL; i++) {
        names[i] = furi_string_alloc();
    }

    File* dir = storage_file_alloc(storage);
    FileInfo file_info;
    char name_buf[128];

    // Reference pass: record offset before each entry and entry metadata
    mu_check(storage_dir_open(dir, STORAGE_DIR_SEEK_TEST_DIR));
    mu_assert_int_eq(0, (int)storage_dir_tell(dir));

    size_t count = 0;
    while(count < STORAGE_DIR_SEEK_TEST_TOTAL) {
        uint32_t pos = storage_dir_tell(dir);
        if(!storage_dir_read(dir, &file_info, name_buf, sizeof(name_buf))) {
            break;
        }
        offsets[count] = pos;
        is_dirs[count] = file_info_is_dir(&file_info);
        furi_string_set_str(names[count], name_buf);
        count++;
    }
    mu_check(!storage_dir_read(dir, &file_info, name_buf, sizeof(name_buf)));
    mu_assert_int_eq(STORAGE_DIR_SEEK_TEST_TOTAL, (int)count);
    mu_check(storage_dir_close(dir));

    // Reopen and seek to forward, backward, end, and start checkpoints
    mu_check(storage_dir_open(dir, STORAGE_DIR_SEEK_TEST_DIR));
    const size_t seek_indices[] = {25, 10, 34, 1, 0, 17};
    for(size_t s = 0; s < COUNT_OF(seek_indices); s++) {
        size_t start_idx = seek_indices[s];
        mu_check(storage_dir_seek(dir, offsets[start_idx]));
        mu_assert_int_eq((int)offsets[start_idx], (int)storage_dir_tell(dir));

        for(size_t i = start_idx; i < count; i++) {
            mu_check(storage_dir_read(dir, &file_info, name_buf, sizeof(name_buf)));
            mu_assert_string_eq(furi_string_get_cstr(names[i]), name_buf);
            mu_check(file_info_is_dir(&file_info) == is_dirs[i]);
        }
        mu_check(!storage_dir_read(dir, &file_info, name_buf, sizeof(name_buf)));
    }

    // Invalid unaligned offset must fail, and seeking back to 0 must recover cleanly
    mu_check(!storage_dir_seek(dir, 1));
    mu_check(storage_dir_seek(dir, 0));
    mu_check(storage_dir_read(dir, &file_info, name_buf, sizeof(name_buf)));
    mu_assert_string_eq(furi_string_get_cstr(names[0]), name_buf);

    mu_check(storage_dir_close(dir));
    storage_file_free(dir);

    for(size_t i = 0; i < STORAGE_DIR_SEEK_TEST_TOTAL; i++) {
        furi_string_free(names[i]);
    }
    storage_simply_remove_recursive(storage, STORAGE_DIR_SEEK_TEST_DIR);
    furi_record_close(RECORD_STORAGE);
}

static int32_t storage_dir_rapid_locker(void* ctx) {
    StorageRapidLockCtx* lock_ctx = ctx;
    Storage* storage = furi_record_open(RECORD_STORAGE);
    File* file = storage_file_alloc(storage);

    for(size_t i = 0; i < lock_ctx->iterations; i++) {
        furi_check(storage_dir_open(file, STORAGE_LOCKED_DIR));
        furi_semaphore_release(lock_ctx->locked);
        furi_check(storage_dir_close(file));
        furi_semaphore_acquire(lock_ctx->next, FuriWaitForever);
    }

    storage_file_free(file);
    furi_record_close(RECORD_STORAGE);
    return 0;
}

MU_TEST(storage_dir_open_not_exist) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    File* file = storage_file_alloc(storage);

    mu_check(!storage_dir_open(file, UNIT_TESTS_PATH("does_not_exist_dir")));
    mu_assert_int_eq(FSE_NOT_EXIST, storage_file_get_error(file));

    storage_file_free(file);
    furi_record_close(RECORD_STORAGE);
}

MU_TEST(storage_dir_open_rapid_unlock) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    File* file = storage_file_alloc(storage);
    StorageRapidLockCtx lock_ctx = {
        .locked = furi_semaphore_alloc(1, 0),
        .next = furi_semaphore_alloc(1, 0),
        .iterations = 20,
    };

    FuriThread* locker_thread =
        furi_thread_alloc_ex("StorageDirRapidLocker", 2048, storage_dir_rapid_locker, &lock_ctx);
    furi_thread_start(locker_thread);

    for(size_t i = 0; i < lock_ctx.iterations; i++) {
        furi_semaphore_acquire(lock_ctx.locked, FuriWaitForever);
        bool result = storage_dir_open(file, STORAGE_LOCKED_DIR);
        mu_assert(result, "cannot open rapidly unlocked dir");
        mu_check(storage_dir_close(file));
        furi_semaphore_release(lock_ctx.next);
    }

    mu_check(furi_thread_join(locker_thread));
    furi_thread_free(locker_thread);
    furi_semaphore_free(lock_ctx.locked);
    furi_semaphore_free(lock_ctx.next);
    storage_file_free(file);
    furi_record_close(RECORD_STORAGE);
}

MU_TEST_SUITE(storage_dir) {
    MU_RUN_TEST(storage_dir_open_close);
    MU_RUN_TEST(storage_dir_open_lock);
    MU_RUN_TEST(storage_dir_open_not_exist);
    MU_RUN_TEST(storage_dir_open_rapid_unlock);
    MU_RUN_TEST(storage_dir_exists_test);
    MU_RUN_TEST(storage_dir_tell_seek);
}

static const char* const storage_copy_test_paths[] = {
    "1",
    "11",
    "111",
    "1/2",
    "1/22",
    "1/222",
    "11/1",
    "111/2",
    "111/22",
    "111/22/33",
};

static const char* const storage_copy_test_files[] = {
    "file.test",
    "1/file.test",
    "111/22/33/file.test",
};

static bool write_file_13DA(Storage* storage, const char* path) {
    File* file = storage_file_alloc(storage);
    bool result = false;
    if(storage_file_open(file, path, FSAM_WRITE, FSOM_CREATE_ALWAYS)) {
        result = storage_file_write(file, "13DA", 4) == 4;
    }
    storage_file_close(file);
    storage_file_free(file);

    return result;
}

static bool check_file_13DA(Storage* storage, const char* path) {
    File* file = storage_file_alloc(storage);
    bool result = false;
    if(storage_file_open(file, path, FSAM_READ, FSOM_OPEN_EXISTING)) {
        char data[10] = {0};
        result = storage_file_read(file, data, 4) == 4;
        if(result) {
            result = memcmp(data, "13DA", 4) == 0;
        }
    }
    storage_file_close(file);
    storage_file_free(file);

    return result;
}

static void storage_dir_create(Storage* storage, const char* base) {
    FuriString* path;
    path = furi_string_alloc();

    storage_common_mkdir(storage, base);

    for(size_t i = 0; i < COUNT_OF(storage_copy_test_paths); i++) {
        furi_string_printf(path, "%s/%s", base, storage_copy_test_paths[i]);
        storage_common_mkdir(storage, furi_string_get_cstr(path));
    }

    for(size_t i = 0; i < COUNT_OF(storage_copy_test_files); i++) {
        furi_string_printf(path, "%s/%s", base, storage_copy_test_files[i]);
        write_file_13DA(storage, furi_string_get_cstr(path));
    }

    furi_string_free(path);
}

static void storage_dir_remove(Storage* storage, const char* base) {
    storage_simply_remove_recursive(storage, base);
}

static bool storage_dir_rename_check(Storage* storage, const char* base) {
    bool result = false;
    FuriString* path;
    path = furi_string_alloc();

    result = (storage_common_stat(storage, base, NULL) == FSE_OK);

    if(result) {
        for(size_t i = 0; i < COUNT_OF(storage_copy_test_paths); i++) {
            furi_string_printf(path, "%s/%s", base, storage_copy_test_paths[i]);
            result = (storage_common_stat(storage, furi_string_get_cstr(path), NULL) == FSE_OK);
            if(!result) {
                break;
            }
        }
    }

    if(result) {
        for(size_t i = 0; i < COUNT_OF(storage_copy_test_files); i++) {
            furi_string_printf(path, "%s/%s", base, storage_copy_test_files[i]);
            result = check_file_13DA(storage, furi_string_get_cstr(path));
            if(!result) {
                break;
            }
        }
    }

    furi_string_free(path);
    return result;
}

MU_TEST(storage_file_rename) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    File* file = storage_file_alloc(storage);

    mu_check(write_file_13DA(storage, UNIT_TESTS_PATH("file.old")));
    mu_check(check_file_13DA(storage, UNIT_TESTS_PATH("file.old")));
    mu_assert_int_eq(
        FSE_OK,
        storage_common_rename(storage, UNIT_TESTS_PATH("file.old"), UNIT_TESTS_PATH("file.new")));
    mu_assert_int_eq(
        FSE_NOT_EXIST, storage_common_stat(storage, UNIT_TESTS_PATH("file.old"), NULL));
    mu_assert_int_eq(FSE_OK, storage_common_stat(storage, UNIT_TESTS_PATH("file.new"), NULL));
    mu_check(check_file_13DA(storage, UNIT_TESTS_PATH("file.new")));
    mu_assert_int_eq(FSE_OK, storage_common_remove(storage, UNIT_TESTS_PATH("file.new")));

    storage_file_free(file);
    furi_record_close(RECORD_STORAGE);
}

static const char* dir_rename_tests[][2] = {
    {UNIT_TESTS_PATH("dir.old"), UNIT_TESTS_PATH("dir.new")},
    {UNIT_TESTS_PATH("test_dir"), UNIT_TESTS_PATH("test_dir-new")},
    {UNIT_TESTS_PATH("test"), UNIT_TESTS_PATH("test-test")},
};

MU_TEST(storage_dir_rename) {
    Storage* storage = furi_record_open(RECORD_STORAGE);

    for(size_t i = 0; i < COUNT_OF(dir_rename_tests); i++) {
        const char* old_path = dir_rename_tests[i][0];
        const char* new_path = dir_rename_tests[i][1];

        storage_dir_create(storage, old_path);
        mu_check(storage_dir_rename_check(storage, old_path));

        mu_assert_int_eq(FSE_OK, storage_common_rename(storage, old_path, new_path));
        mu_assert_int_eq(FSE_NOT_EXIST, storage_common_stat(storage, old_path, NULL));
        mu_check(storage_dir_rename_check(storage, new_path));

        storage_dir_remove(storage, new_path);
        mu_assert_int_eq(FSE_NOT_EXIST, storage_common_stat(storage, new_path, NULL));
    }

    furi_record_close(RECORD_STORAGE);
}

MU_TEST(storage_equiv_and_subdir) {
    Storage* storage = furi_record_open(RECORD_STORAGE);

    mu_assert_int_eq(
        true,
        storage_common_equivalent_path(storage, UNIT_TESTS_PATH("blah"), UNIT_TESTS_PATH("blah")));
    mu_assert_int_eq(
        true,
        storage_common_equivalent_path(
            storage, UNIT_TESTS_PATH("blah/"), UNIT_TESTS_PATH("blah/")));
    mu_assert_int_eq(
        false,
        storage_common_equivalent_path(
            storage, UNIT_TESTS_PATH("blah"), UNIT_TESTS_PATH("blah-blah")));
    mu_assert_int_eq(
        false,
        storage_common_equivalent_path(
            storage, UNIT_TESTS_PATH("blah/"), UNIT_TESTS_PATH("blah-blah/")));

    mu_assert_int_eq(
        true, storage_common_is_subdir(storage, UNIT_TESTS_PATH("blah"), UNIT_TESTS_PATH("blah")));
    mu_assert_int_eq(
        true,
        storage_common_is_subdir(storage, UNIT_TESTS_PATH("blah"), UNIT_TESTS_PATH("blah/blah")));
    mu_assert_int_eq(
        false,
        storage_common_is_subdir(storage, UNIT_TESTS_PATH("blah/blah"), UNIT_TESTS_PATH("blah")));
    mu_assert_int_eq(
        false,
        storage_common_is_subdir(storage, UNIT_TESTS_PATH("blah"), UNIT_TESTS_PATH("blah-blah")));

    furi_record_close(RECORD_STORAGE);
}

static bool storage_dir_find_exact_name(Storage* storage, const char* dir_path, const char* name) {
    File* dir = storage_file_alloc(storage);
    bool found = false;
    if(storage_dir_open(dir, dir_path)) {
        char entry_name[128];
        while(storage_dir_read(dir, NULL, entry_name, sizeof(entry_name))) {
            if(strcmp(entry_name, name) == 0) {
                found = true;
                break;
            }
        }
        storage_dir_close(dir);
    }
    storage_file_free(dir);
    return found;
}

#define STORAGE_RENAME_CASE_DIR UNIT_TESTS_PATH("rename_case_test")

MU_TEST(storage_file_rename_case_only) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    storage_simply_remove_recursive(storage, STORAGE_RENAME_CASE_DIR);
    mu_assert_int_eq(FSE_OK, storage_common_mkdir(storage, STORAGE_RENAME_CASE_DIR));

    const char* path_lower = STORAGE_RENAME_CASE_DIR "/file.old";
    const char* path_mixed = STORAGE_RENAME_CASE_DIR "/File.Old";
    const char* path_upper = STORAGE_RENAME_CASE_DIR "/FILE.OLD";
    const char* path_other = STORAGE_RENAME_CASE_DIR "/other.txt";
    const char* path_other_upper = STORAGE_RENAME_CASE_DIR "/OTHER.TXT";

    mu_check(write_file_13DA(storage, path_lower));
    mu_check(storage_dir_find_exact_name(storage, STORAGE_RENAME_CASE_DIR, "file.old"));

    // Case-only rename via storage_common_rename
    mu_assert_int_eq(FSE_OK, storage_common_rename(storage, path_lower, path_mixed));
    mu_check(storage_dir_find_exact_name(storage, STORAGE_RENAME_CASE_DIR, "File.Old"));
    mu_check(!storage_dir_find_exact_name(storage, STORAGE_RENAME_CASE_DIR, "file.old"));
    mu_check(check_file_13DA(storage, path_mixed));

    // Identical-path no-op via storage_common_rename
    mu_assert_int_eq(FSE_OK, storage_common_rename(storage, path_mixed, path_mixed));
    mu_check(storage_dir_find_exact_name(storage, STORAGE_RENAME_CASE_DIR, "File.Old"));
    mu_check(check_file_13DA(storage, path_mixed));

    // Case-only rename via storage_common_rename_safe
    mu_assert_int_eq(FSE_OK, storage_common_rename_safe(storage, path_mixed, path_upper));
    mu_check(storage_dir_find_exact_name(storage, STORAGE_RENAME_CASE_DIR, "FILE.OLD"));
    mu_check(!storage_dir_find_exact_name(storage, STORAGE_RENAME_CASE_DIR, "File.Old"));
    mu_check(check_file_13DA(storage, path_upper));

    // Identical-path no-op via storage_common_rename_safe
    mu_assert_int_eq(FSE_OK, storage_common_rename_safe(storage, path_upper, path_upper));
    mu_check(storage_dir_find_exact_name(storage, STORAGE_RENAME_CASE_DIR, "FILE.OLD"));
    mu_check(check_file_13DA(storage, path_upper));

    // Rejection of rename onto a different existing file (exact and case-insensitive)
    mu_check(storage_file_create(storage, path_other, "other"));
    mu_assert_int_eq(FSE_EXIST, storage_common_rename_safe(storage, path_upper, path_other));
    mu_assert_int_eq(FSE_EXIST, storage_common_rename_safe(storage, path_upper, path_other_upper));
    mu_check(storage_dir_find_exact_name(storage, STORAGE_RENAME_CASE_DIR, "FILE.OLD"));
    mu_check(storage_dir_find_exact_name(storage, STORAGE_RENAME_CASE_DIR, "other.txt"));
    mu_check(check_file_13DA(storage, path_upper));

    storage_simply_remove_recursive(storage, STORAGE_RENAME_CASE_DIR);
    furi_record_close(RECORD_STORAGE);
}

MU_TEST_SUITE(storage_rename) {
    MU_RUN_TEST(storage_file_rename);
    MU_RUN_TEST(storage_file_rename_case_only);
    MU_RUN_TEST(storage_dir_rename);
    MU_RUN_TEST(storage_equiv_and_subdir);

    Storage* storage = furi_record_open(RECORD_STORAGE);
    for(size_t i = 0; i < COUNT_OF(dir_rename_tests); i++) {
        storage_dir_remove(storage, dir_rename_tests[i][0]);
        storage_dir_remove(storage, dir_rename_tests[i][1]);
    }
    furi_record_close(RECORD_STORAGE);
}

#define APPSDATA_APP_PATH(path) APPS_DATA_PATH "/" path

static const char* storage_test_apps[] = {
    "-_twilight_-",
    "-_rainbow_-",
    "-_pinkie_-",
    "-_apple_-",
    "-_flutter_-",
    "-_rare_-",
};

static size_t storage_test_apps_count = COUNT_OF(storage_test_apps);

static int32_t storage_test_app(void* arg) {
    UNUSED(arg);
    Storage* storage = furi_record_open(RECORD_STORAGE);
    storage_common_remove(storage, "/data/test");
    int32_t ret = storage_file_create(storage, "/data/test", "test");
    furi_record_close(RECORD_STORAGE);
    return ret;
}

MU_TEST(test_storage_data_path_apps) {
    for(size_t i = 0; i < storage_test_apps_count; i++) {
        FuriThread* thread =
            furi_thread_alloc_ex(storage_test_apps[i], 1024, storage_test_app, NULL);
        furi_thread_set_appid(thread, storage_test_apps[i]);
        furi_thread_start(thread);
        furi_thread_join(thread);

        mu_assert_int_eq(true, furi_thread_get_return_code(thread));

        // Check if app data dir and file exists
        Storage* storage = furi_record_open(RECORD_STORAGE);
        FuriString* expected = furi_string_alloc();
        furi_string_printf(expected, APPSDATA_APP_PATH("%s"), storage_test_apps[i]);

        mu_check(storage_dir_exists(storage, furi_string_get_cstr(expected)));
        furi_string_cat(expected, "/test");
        mu_check(storage_file_exists(storage, furi_string_get_cstr(expected)));

        furi_string_printf(expected, APPSDATA_APP_PATH("%s"), storage_test_apps[i]);
        storage_simply_remove_recursive(storage, furi_string_get_cstr(expected));

        furi_record_close(RECORD_STORAGE);

        furi_string_free(expected);
        furi_thread_free(thread);
    }
}

MU_TEST(test_storage_data_path) {
    Storage* storage = furi_record_open(RECORD_STORAGE);

    File* file = storage_file_alloc(storage);
    mu_check(storage_dir_open(file, "/data"));
    mu_check(storage_dir_close(file));
    storage_file_free(file);

    // check that appsdata folder exists
    mu_check(storage_dir_exists(storage, APPS_DATA_PATH));

    furi_record_close(RECORD_STORAGE);
}

MU_TEST(test_storage_common_migrate) {
    Storage* storage = furi_record_open(RECORD_STORAGE);

    // Setup test folders
    storage_simply_remove_recursive(storage, UNIT_TESTS_PATH("migrate_old"));
    storage_simply_remove_recursive(storage, UNIT_TESTS_PATH("migrate_new"));

    // Test migration from non existing
    mu_assert_int_eq(
        FSE_OK,
        storage_common_migrate(
            storage, UNIT_TESTS_PATH("migrate_old"), UNIT_TESTS_PATH("migrate_new")));

    // Test migration from existing folder to non existing
    mu_assert_int_eq(FSE_OK, storage_common_mkdir(storage, UNIT_TESTS_PATH("migrate_old")));
    mu_check(storage_file_create(storage, UNIT_TESTS_PATH("migrate_old/file1"), "test1"));
    mu_check(storage_file_create(storage, UNIT_TESTS_PATH("migrate_old/file2.ext"), "test2"));
    mu_check(storage_file_create(storage, UNIT_TESTS_PATH("migrate_old/file3.ext.ext"), "test3"));
    mu_assert_int_eq(
        FSE_OK,
        storage_common_migrate(
            storage, UNIT_TESTS_PATH("migrate_old"), UNIT_TESTS_PATH("migrate_new")));

    mu_check(storage_file_exists(storage, UNIT_TESTS_PATH("migrate_new/file1")));
    mu_check(storage_file_exists(storage, UNIT_TESTS_PATH("migrate_new/file2.ext")));
    mu_check(storage_file_exists(storage, UNIT_TESTS_PATH("migrate_new/file3.ext.ext")));
    mu_check(storage_dir_exists(storage, UNIT_TESTS_PATH("migrate_new")));
    mu_check(!storage_dir_exists(storage, UNIT_TESTS_PATH("migrate_old")));

    // Test migration from existing folder to existing folder
    mu_assert_int_eq(FSE_OK, storage_common_mkdir(storage, UNIT_TESTS_PATH("migrate_old")));
    mu_check(storage_file_create(storage, UNIT_TESTS_PATH("migrate_old/file1"), "test1"));
    mu_check(storage_file_create(storage, UNIT_TESTS_PATH("migrate_old/file2.ext"), "test2"));
    mu_check(storage_file_create(storage, UNIT_TESTS_PATH("migrate_old/file3.ext.ext"), "test3"));

    mu_assert_int_eq(
        FSE_OK,
        storage_common_migrate(
            storage, UNIT_TESTS_PATH("migrate_old"), UNIT_TESTS_PATH("migrate_new")));

    mu_check(storage_file_exists(storage, UNIT_TESTS_PATH("migrate_new/file1")));
    mu_check(storage_file_exists(storage, UNIT_TESTS_PATH("migrate_new/file2.ext")));
    mu_check(storage_file_exists(storage, UNIT_TESTS_PATH("migrate_new/file3.ext.ext")));
    mu_check(storage_file_exists(storage, UNIT_TESTS_PATH("migrate_new/file11")));
    mu_check(storage_file_exists(storage, UNIT_TESTS_PATH("migrate_new/file21.ext")));
    mu_check(storage_file_exists(storage, UNIT_TESTS_PATH("migrate_new/file3.ext1.ext")));
    mu_check(storage_dir_exists(storage, UNIT_TESTS_PATH("migrate_new")));
    mu_check(!storage_dir_exists(storage, UNIT_TESTS_PATH("migrate_old")));

    storage_simply_remove_recursive(storage, UNIT_TESTS_PATH("migrate_old"));
    storage_simply_remove_recursive(storage, UNIT_TESTS_PATH("migrate_new"));

    // Test migration from empty folder to existing file
    // Expected result: FSE_OK, folder removed, file untouched
    mu_assert_int_eq(FSE_OK, storage_common_mkdir(storage, UNIT_TESTS_PATH("migrate_old")));
    mu_check(storage_file_create(storage, UNIT_TESTS_PATH("migrate_new"), "test1"));

    mu_assert_int_eq(
        FSE_OK,
        storage_common_migrate(
            storage, UNIT_TESTS_PATH("migrate_old"), UNIT_TESTS_PATH("migrate_new")));

    mu_check(storage_file_exists(storage, UNIT_TESTS_PATH("migrate_new")));
    mu_check(!storage_dir_exists(storage, UNIT_TESTS_PATH("migrate_old")));

    storage_simply_remove_recursive(storage, UNIT_TESTS_PATH("migrate_old"));
    storage_simply_remove_recursive(storage, UNIT_TESTS_PATH("migrate_new"));

    // Test migration from empty folder to existing folder
    // Expected result: FSE_OK, old folder removed, new folder untouched
    mu_assert_int_eq(FSE_OK, storage_common_mkdir(storage, UNIT_TESTS_PATH("migrate_old")));
    mu_assert_int_eq(FSE_OK, storage_common_mkdir(storage, UNIT_TESTS_PATH("migrate_new")));

    mu_assert_int_eq(
        FSE_OK,
        storage_common_migrate(
            storage, UNIT_TESTS_PATH("migrate_old"), UNIT_TESTS_PATH("migrate_new")));

    mu_check(storage_dir_exists(storage, UNIT_TESTS_PATH("migrate_new")));
    mu_check(!storage_dir_exists(storage, UNIT_TESTS_PATH("migrate_old")));

    storage_simply_remove_recursive(storage, UNIT_TESTS_PATH("migrate_old"));
    storage_simply_remove_recursive(storage, UNIT_TESTS_PATH("migrate_new"));

    // Test migration from existing file to non existing, no extension
    mu_check(storage_file_create(storage, UNIT_TESTS_PATH("migrate_old"), "test1"));

    mu_assert_int_eq(
        FSE_OK,
        storage_common_migrate(
            storage, UNIT_TESTS_PATH("migrate_old"), UNIT_TESTS_PATH("migrate_new")));

    mu_check(storage_file_exists(storage, UNIT_TESTS_PATH("migrate_new")));
    mu_check(!storage_file_exists(storage, UNIT_TESTS_PATH("migrate_old")));

    storage_simply_remove_recursive(storage, UNIT_TESTS_PATH("migrate_old"));
    storage_simply_remove_recursive(storage, UNIT_TESTS_PATH("migrate_new"));

    // Test migration from existing file to non existing, with extension
    mu_check(storage_file_create(storage, UNIT_TESTS_PATH("migrate_old.file"), "test1"));

    mu_assert_int_eq(
        FSE_OK,
        storage_common_migrate(
            storage, UNIT_TESTS_PATH("migrate_old.file"), UNIT_TESTS_PATH("migrate_new.file")));

    mu_check(storage_file_exists(storage, UNIT_TESTS_PATH("migrate_new.file")));
    mu_check(!storage_file_exists(storage, UNIT_TESTS_PATH("migrate_old.file")));

    storage_simply_remove_recursive(storage, UNIT_TESTS_PATH("migrate_old.file"));
    storage_simply_remove_recursive(storage, UNIT_TESTS_PATH("migrate_new.file"));

    // Test migration from existing file to existing file, no extension
    mu_check(storage_file_create(storage, UNIT_TESTS_PATH("migrate_old"), "test1"));
    mu_check(storage_file_create(storage, UNIT_TESTS_PATH("migrate_new"), "test2"));

    mu_assert_int_eq(
        FSE_OK,
        storage_common_migrate(
            storage, UNIT_TESTS_PATH("migrate_old"), UNIT_TESTS_PATH("migrate_new")));

    mu_check(storage_file_exists(storage, UNIT_TESTS_PATH("migrate_new")));
    mu_check(!storage_file_exists(storage, UNIT_TESTS_PATH("migrate_old")));
    mu_check(storage_file_exists(storage, UNIT_TESTS_PATH("migrate_new1")));

    storage_simply_remove_recursive(storage, UNIT_TESTS_PATH("migrate_old"));
    storage_simply_remove_recursive(storage, UNIT_TESTS_PATH("migrate_new"));
    storage_simply_remove_recursive(storage, UNIT_TESTS_PATH("migrate_new1"));

    // Test migration from existing file to existing file, with extension
    mu_check(storage_file_create(storage, UNIT_TESTS_PATH("migrate_old.file"), "test1"));
    mu_check(storage_file_create(storage, UNIT_TESTS_PATH("migrate_new.file"), "test2"));

    mu_assert_int_eq(
        FSE_OK,
        storage_common_migrate(
            storage, UNIT_TESTS_PATH("migrate_old.file"), UNIT_TESTS_PATH("migrate_new.file")));

    mu_check(storage_file_exists(storage, UNIT_TESTS_PATH("migrate_new.file")));
    mu_check(!storage_file_exists(storage, UNIT_TESTS_PATH("migrate_old.file")));
    mu_check(storage_file_exists(storage, UNIT_TESTS_PATH("migrate_new1.file")));

    storage_simply_remove_recursive(storage, UNIT_TESTS_PATH("migrate_old.file"));
    storage_simply_remove_recursive(storage, UNIT_TESTS_PATH("migrate_new.file"));
    storage_simply_remove_recursive(storage, UNIT_TESTS_PATH("migrate_new1.file"));

    // Test migration from existing file to existing folder
    mu_check(storage_file_create(storage, UNIT_TESTS_PATH("migrate_old"), "test1"));
    mu_assert_int_eq(FSE_OK, storage_common_mkdir(storage, UNIT_TESTS_PATH("migrate_new")));

    mu_assert_int_eq(
        FSE_OK,
        storage_common_migrate(
            storage, UNIT_TESTS_PATH("migrate_old"), UNIT_TESTS_PATH("migrate_new")));

    mu_check(storage_dir_exists(storage, UNIT_TESTS_PATH("migrate_new")));
    mu_check(!storage_file_exists(storage, UNIT_TESTS_PATH("migrate_old")));
    mu_check(storage_file_exists(storage, UNIT_TESTS_PATH("migrate_new1")));

    storage_simply_remove_recursive(storage, UNIT_TESTS_PATH("migrate_old"));
    storage_simply_remove_recursive(storage, UNIT_TESTS_PATH("migrate_new"));
    storage_simply_remove_recursive(storage, UNIT_TESTS_PATH("migrate_new1"));

    furi_record_close(RECORD_STORAGE);
}

#define MD5_HASH_SIZE (16)
#include <lib/toolbox/md5_calc.h>

MU_TEST(test_md5_calc) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    File* file = storage_file_alloc(storage);

    const char* path = UNIT_TESTS_RESOURCES_PATH("storage/md5.txt");
    const char* md5_cstr = "2a456fa43e75088fdde41c93159d62a2";
    const uint8_t md5[MD5_HASH_SIZE] = {
        0x2a,
        0x45,
        0x6f,
        0xa4,
        0x3e,
        0x75,
        0x08,
        0x8f,
        0xdd,
        0xe4,
        0x1c,
        0x93,
        0x15,
        0x9d,
        0x62,
        0xa2,
    };

    uint8_t md5_output[MD5_HASH_SIZE];
    FuriString* md5_output_str = furi_string_alloc();
    memset(md5_output, 0, MD5_HASH_SIZE);

    mu_check(md5_calc_file(file, path, md5_output, NULL));
    mu_check(md5_string_calc_file(file, path, md5_output_str, NULL));

    mu_assert_mem_eq(md5, md5_output, MD5_HASH_SIZE);
    mu_assert_string_eq(md5_cstr, furi_string_get_cstr(md5_output_str));

    storage_file_free(file);
    furi_string_free(md5_output_str);
    furi_record_close(RECORD_STORAGE);
}

#define STORAGE_NEXT_FILENAME_DIR UNIT_TESTS_PATH("next_filename_test")

static void storage_next_filename_setup(void) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    storage_simply_remove_recursive(storage, STORAGE_NEXT_FILENAME_DIR);
    mu_check(storage_simply_mkdir(storage, STORAGE_NEXT_FILENAME_DIR));
    furi_record_close(RECORD_STORAGE);
}

static void storage_next_filename_teardown(void) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    storage_simply_remove_recursive(storage, STORAGE_NEXT_FILENAME_DIR);
    furi_record_close(RECORD_STORAGE);
}

MU_TEST(test_storage_get_next_filename_empty) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    FuriString* next = furi_string_alloc();

    storage_get_next_filename(storage, STORAGE_NEXT_FILENAME_DIR, "capture", ".sub", next, 255);
    mu_assert_string_eq("capture", furi_string_get_cstr(next));

    furi_string_free(next);
    furi_record_close(RECORD_STORAGE);
}

MU_TEST(test_storage_get_next_filename_contiguous) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    FuriString* next = furi_string_alloc();

    mu_check(storage_file_create(storage, STORAGE_NEXT_FILENAME_DIR "/capture.sub", "0"));
    mu_check(storage_file_create(storage, STORAGE_NEXT_FILENAME_DIR "/capture1.sub", "1"));
    mu_check(storage_file_create(storage, STORAGE_NEXT_FILENAME_DIR "/capture2.sub", "2"));

    storage_get_next_filename(storage, STORAGE_NEXT_FILENAME_DIR, "capture", ".sub", next, 255);
    mu_assert_string_eq("capture3", furi_string_get_cstr(next));

    // Also verify empty extension
    mu_check(storage_file_create(storage, STORAGE_NEXT_FILENAME_DIR "/plain", "0"));
    mu_check(storage_file_create(storage, STORAGE_NEXT_FILENAME_DIR "/plain1", "1"));
    storage_get_next_filename(storage, STORAGE_NEXT_FILENAME_DIR, "plain", "", next, 255);
    mu_assert_string_eq("plain2", furi_string_get_cstr(next));

    furi_string_free(next);
    furi_record_close(RECORD_STORAGE);
}

MU_TEST(test_storage_get_next_filename_holes) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    FuriString* next = furi_string_alloc();

    mu_check(storage_file_create(storage, STORAGE_NEXT_FILENAME_DIR "/hole.sub", "0"));
    mu_check(storage_file_create(storage, STORAGE_NEXT_FILENAME_DIR "/hole1.sub", "1"));
    mu_check(storage_file_create(storage, STORAGE_NEXT_FILENAME_DIR "/hole3.sub", "3"));

    storage_get_next_filename(storage, STORAGE_NEXT_FILENAME_DIR, "hole", ".sub", next, 255);
    mu_assert_string_eq("hole2", furi_string_get_cstr(next));

    // Missing base name with numbered entry present should return base name
    mu_check(storage_file_create(storage, STORAGE_NEXT_FILENAME_DIR "/only1.sub", "1"));
    storage_get_next_filename(storage, STORAGE_NEXT_FILENAME_DIR, "only", ".sub", next, 255);
    mu_assert_string_eq("only", furi_string_get_cstr(next));

    furi_string_free(next);
    furi_record_close(RECORD_STORAGE);
}

MU_TEST(test_storage_get_next_filename_case_insensitive) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    FuriString* next = furi_string_alloc();

    mu_check(storage_file_create(storage, STORAGE_NEXT_FILENAME_DIR "/CASE.SUB", "0"));
    mu_check(storage_file_create(storage, STORAGE_NEXT_FILENAME_DIR "/Case1.Sub", "1"));

    storage_get_next_filename(storage, STORAGE_NEXT_FILENAME_DIR, "case", ".sub", next, 255);
    mu_assert_string_eq("case2", furi_string_get_cstr(next));

    furi_string_free(next);
    furi_record_close(RECORD_STORAGE);
}

MU_TEST(test_storage_get_next_filename_leading_zeros) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    FuriString* next = furi_string_alloc();

    mu_check(storage_file_create(storage, STORAGE_NEXT_FILENAME_DIR "/zero.sub", "0"));
    mu_check(storage_file_create(storage, STORAGE_NEXT_FILENAME_DIR "/zero0.sub", "z0"));
    mu_check(storage_file_create(storage, STORAGE_NEXT_FILENAME_DIR "/zero01.sub", "z01"));
    mu_check(storage_file_create(storage, STORAGE_NEXT_FILENAME_DIR "/zero02.sub", "z02"));
    mu_check(storage_file_create(storage, STORAGE_NEXT_FILENAME_DIR "/zero1a.sub", "z1a"));

    storage_get_next_filename(storage, STORAGE_NEXT_FILENAME_DIR, "zero", ".sub", next, 255);
    mu_assert_string_eq("zero1", furi_string_get_cstr(next));

    furi_string_free(next);
    furi_record_close(RECORD_STORAGE);
}

MU_TEST(test_storage_get_next_filename_max_len) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    FuriString* next = furi_string_alloc();

    mu_check(storage_file_create(storage, STORAGE_NEXT_FILENAME_DIR "/limit.sub", "0"));
    mu_check(storage_file_create(storage, STORAGE_NEXT_FILENAME_DIR "/limit1.sub", "1"));

    // max_len <= strlen(filename) returns original filename
    storage_get_next_filename(storage, STORAGE_NEXT_FILENAME_DIR, "limit", ".sub", next, 5);
    mu_assert_string_eq("limit", furi_string_get_cstr(next));

    storage_get_next_filename(storage, STORAGE_NEXT_FILENAME_DIR, "limit", ".sub", next, 3);
    mu_assert_string_eq("limit", furi_string_get_cstr(next));

    // max_len > strlen(filename) returns numbered filename
    storage_get_next_filename(storage, STORAGE_NEXT_FILENAME_DIR, "limit", ".sub", next, 6);
    mu_assert_string_eq("limit2", furi_string_get_cstr(next));

    furi_string_free(next);
    furi_record_close(RECORD_STORAGE);
}

MU_TEST(test_storage_get_next_filename_missing_dir) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    FuriString* next = furi_string_alloc();
    const char* missing_dir = UNIT_TESTS_PATH("next_filename_missing_dir");

    storage_simply_remove_recursive(storage, missing_dir);
    storage_get_next_filename(storage, missing_dir, "missing", ".sub", next, 255);
    mu_assert_string_eq("missing", furi_string_get_cstr(next));

    furi_string_free(next);
    furi_record_close(RECORD_STORAGE);
}

MU_TEST(test_storage_get_next_filename_benchmark) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    FuriString* path = furi_string_alloc();
    FuriString* next = furi_string_alloc();

    mu_check(storage_file_create(storage, STORAGE_NEXT_FILENAME_DIR "/bench.sub", "0"));
    for(uint32_t i = 1; i < 100u; i++) {
        furi_string_printf(path, "%s/bench%lu.sub", STORAGE_NEXT_FILENAME_DIR, (unsigned long)i);
        mu_check(storage_file_create(storage, furi_string_get_cstr(path), "x"));
    }

    const uint32_t start_tick = furi_get_tick();
    storage_get_next_filename(storage, STORAGE_NEXT_FILENAME_DIR, "bench", ".sub", next, 255);
    const uint32_t elapsed_ticks = furi_get_tick() - start_tick;

    mu_assert_string_eq("bench100", furi_string_get_cstr(next));
    mu_check(elapsed_ticks < furi_ms_to_ticks(1000));

    furi_string_free(next);
    furi_string_free(path);
    furi_record_close(RECORD_STORAGE);
}

MU_TEST_SUITE(test_data_path) {
    MU_RUN_TEST(test_storage_data_path);
    MU_RUN_TEST(test_storage_data_path_apps);
}

MU_TEST_SUITE(test_storage_common) {
    MU_RUN_TEST(test_storage_common_migrate);
}

MU_TEST_SUITE(test_storage_get_next_filename) {
    MU_SUITE_CONFIGURE(&storage_next_filename_setup, &storage_next_filename_teardown);
    MU_RUN_TEST(test_storage_get_next_filename_empty);
    MU_RUN_TEST(test_storage_get_next_filename_contiguous);
    MU_RUN_TEST(test_storage_get_next_filename_holes);
    MU_RUN_TEST(test_storage_get_next_filename_case_insensitive);
    MU_RUN_TEST(test_storage_get_next_filename_leading_zeros);
    MU_RUN_TEST(test_storage_get_next_filename_max_len);
    MU_RUN_TEST(test_storage_get_next_filename_missing_dir);
    MU_RUN_TEST(test_storage_get_next_filename_benchmark);
}

MU_TEST_SUITE(test_md5_calc_suite) {
    MU_RUN_TEST(test_md5_calc);
}

#define ALIAS_CACHE_TEST_APPID "-_alias_cache_ut_-"

typedef struct {
    const FS_Api* orig_api;
    FS_Api wrapped_api;
    uint32_t int_dir_stat_calls;
    uint32_t apps_data_stat_calls;
} StorageAliasStatSpy;

static StorageAliasStatSpy alias_stat_spy;

static FS_Error storage_alias_spy_stat(void* ctx, const char* path, FileInfo* fileinfo) {
    if(strcasecmp(path, "/" STORAGE_INTERNAL_DIR_NAME) == 0) {
        alias_stat_spy.int_dir_stat_calls++;
    } else if(strncasecmp(path, "/apps_data/", strlen("/apps_data/")) == 0) {
        const char* rest = path + strlen("/apps_data/");
        if(strchr(rest, '/') == NULL) {
            alias_stat_spy.apps_data_stat_calls++;
        }
    }
    return alias_stat_spy.orig_api->common.stat(ctx, path, fileinfo);
}

static void storage_alias_spy_install(Storage* storage) {
    memset(&alias_stat_spy, 0, sizeof(alias_stat_spy));
    alias_stat_spy.orig_api = storage->storage[ST_EXT].fs_api;
    // FS_Api members are const, so replace the stat pointer in a raw copy
    FS_Error (*const spy_stat)(void*, const char*, FileInfo*) = storage_alias_spy_stat;
    uint8_t* wrapped = (uint8_t*)&alias_stat_spy.wrapped_api;
    memcpy(wrapped, alias_stat_spy.orig_api, sizeof(FS_Api));
    memcpy(wrapped + offsetof(FS_Api, common.stat), &spy_stat, sizeof(spy_stat));
    storage->storage[ST_EXT].fs_api = &alias_stat_spy.wrapped_api;
}

static void storage_alias_spy_reset(void) {
    alias_stat_spy.int_dir_stat_calls = 0;
    alias_stat_spy.apps_data_stat_calls = 0;
}

static void storage_alias_spy_uninstall(Storage* storage) {
    if(alias_stat_spy.orig_api != NULL) {
        storage->storage[ST_EXT].fs_api = alias_stat_spy.orig_api;
        alias_stat_spy.orig_api = NULL;
    }
}

#define ALIAS_CACHE_TEST_INT_BACKUP EXT_PATH(".int_ut_alias_bak")

// Also runs after a failed test. The spy is in this plugin: if it stayed in place, the Flipper would
// crash once the plugin is unloaded. And the settings of the Flipper would stay in the backup
static void storage_alias_teardown(void) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    storage_alias_spy_uninstall(storage);
    if(storage_dir_exists(storage, ALIAS_CACHE_TEST_INT_BACKUP)) {
        storage_simply_remove_recursive(storage, EXT_PATH(STORAGE_INTERNAL_DIR_NAME));
        storage_common_rename(
            storage, ALIAS_CACHE_TEST_INT_BACKUP, EXT_PATH(STORAGE_INTERNAL_DIR_NAME));
    }
    furi_record_close(RECORD_STORAGE);
}

typedef struct {
    bool run_repeated;
    bool result;
} AliasDataWorkerCtx;

static int32_t storage_alias_data_worker(void* arg) {
    AliasDataWorkerCtx* ctx = arg;
    Storage* storage = furi_record_open(RECORD_STORAGE);
    ctx->result = false;

    do {
        if(!ctx->run_repeated) {
            FuriString* path = furi_string_alloc_set("/data/probe.txt");
            storage_common_resolve_path_and_ensure_app_directory(storage, path);
            furi_string_free(path);
            ctx->result = true;
            break;
        }

        // Read-only commands with create_folders == false must not trigger alias stat
        uint32_t ts = 0;
        if(storage_common_timestamp(storage, "/data/missing", &ts) != FSE_OK) break;
        if(!storage_common_equivalent_path(
               storage, "/data/a", APPS_DATA_PATH "/" ALIAS_CACHE_TEST_APPID "/A")) {
            break;
        }
        if(alias_stat_spy.apps_data_stat_calls != 0) break;

        // First create_folders == true creates/verifies app data dir once
        if(!storage_file_create(storage, "/data/cache_test.bin", "ok")) break;
        if(alias_stat_spy.apps_data_stat_calls != 1) break;

        // Repeated opens, stats, renames, and path comparisons hit cache with 0 alias stats
        storage_alias_spy_reset();
        File* file = storage_file_alloc(storage);
        bool loop_ok = true;
        for(uint32_t i = 0; i < 5; i++) {
            if(!storage_file_open(file, "/data/cache_test.bin", FSAM_READ, FSOM_OPEN_EXISTING)) {
                loop_ok = false;
                break;
            }
            storage_file_close(file);

            if(storage_common_stat(storage, "/data/cache_test.bin", NULL) != FSE_OK) {
                loop_ok = false;
                break;
            }
            if(storage_common_rename(storage, "/data/cache_test.bin", "/data/cache_test2.bin") !=
               FSE_OK) {
                loop_ok = false;
                break;
            }
            if(storage_common_rename(storage, "/data/cache_test2.bin", "/data/cache_test.bin") !=
               FSE_OK) {
                loop_ok = false;
                break;
            }
            if(!storage_common_equivalent_path(
                   storage, "/data/cache_test.bin", "/data/CACHE_TEST.BIN")) {
                loop_ok = false;
                break;
            }
        }
        storage_file_free(file);
        if(!loop_ok) break;
        if(alias_stat_spy.apps_data_stat_calls != 0) break;

        ctx->result = true;
    } while(false);

    furi_record_close(RECORD_STORAGE);
    return ctx->result ? 0 : -1;
}

MU_TEST(test_storage_alias_cache_readonly_and_repeated) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    const char* app_data_dir = APPS_DATA_PATH "/" ALIAS_CACHE_TEST_APPID;

    storage_simply_remove_recursive(storage, app_data_dir);
    storage_simply_remove(storage, STORAGE_INT_PATH_PREFIX "/.ut_alias_cache");
    storage_simply_remove(storage, STORAGE_INT_PATH_PREFIX "/.ut_alias_cache2");

    // Reset cache to test cold start
    storage->int_dir_exists = false;
    furi_string_reset(storage->cached_apps_data_appid);
    storage_alias_spy_install(storage);

    // Read-only commands on /int (create_folders == false) must not stat /ext/.int
    uint32_t ts = 0;
    mu_assert_int_eq(FSE_OK, storage_common_timestamp(storage, "/int/.ut_missing", &ts));
    mu_check(storage_common_equivalent_path(
        storage, "/int/a", EXT_PATH(STORAGE_INTERNAL_DIR_NAME "/A")));
    mu_assert_int_eq(
        FSE_NOT_EXIST, storage_common_rename(storage, "/int/.ut_missing_a", "/int/.ut_missing_b"));
    mu_assert_int_eq(FSE_NOT_EXIST, storage_common_stat(storage, "/int/.ut_missing_a", NULL));
    mu_assert_int_eq(0, alias_stat_spy.int_dir_stat_calls);
    mu_check(!storage->int_dir_exists);

    // First create_folders == true on /int checks /ext/.int once and caches it
    storage_alias_spy_reset();
    mu_check(storage_file_create(storage, "/int/.ut_alias_cache", "v1"));
    mu_assert_int_eq(1, alias_stat_spy.int_dir_stat_calls);
    mu_check(storage->int_dir_exists);

    // Repeated /int opens, stats, renames, and equivalent_path must perform 0 /ext/.int stats
    storage_alias_spy_reset();
    File* file = storage_file_alloc(storage);
    for(uint32_t i = 0; i < 5; i++) {
        mu_check(storage_file_open(file, "/int/.ut_alias_cache", FSAM_READ, FSOM_OPEN_EXISTING));
        mu_check(storage_file_close(file));
        mu_assert_int_eq(FSE_OK, storage_common_stat(storage, "/int/.ut_alias_cache", NULL));
        mu_assert_int_eq(
            FSE_OK,
            storage_common_rename(storage, "/int/.ut_alias_cache", "/int/.ut_alias_cache2"));
        mu_assert_int_eq(
            FSE_OK,
            storage_common_rename(storage, "/int/.ut_alias_cache2", "/int/.ut_alias_cache"));
        mu_check(storage_common_equivalent_path(
            storage, "/int/.ut_alias_cache", "/int/.UT_ALIAS_CACHE"));
    }
    storage_file_free(file);
    mu_assert_int_eq(0, alias_stat_spy.int_dir_stat_calls);

    // Test /data caching and stat counts in a dedicated thread with isolated appid
    storage_alias_spy_reset();
    AliasDataWorkerCtx ctx = {.run_repeated = true, .result = false};
    FuriThread* thread =
        furi_thread_alloc_ex("AliasCacheDataUT", 2048, storage_alias_data_worker, &ctx);
    furi_thread_set_appid(thread, ALIAS_CACHE_TEST_APPID);
    furi_thread_start(thread);
    furi_thread_join(thread);
    furi_thread_free(thread);
    mu_check(ctx.result);

    storage_alias_spy_uninstall(storage);
    storage_simply_remove(storage, STORAGE_INT_PATH_PREFIX "/.ut_alias_cache");
    storage_simply_remove(storage, STORAGE_INT_PATH_PREFIX "/.ut_alias_cache2");
    storage_simply_remove_recursive(storage, app_data_dir);
    furi_record_close(RECORD_STORAGE);
}

MU_TEST(test_storage_alias_cache_invalidation_remove_rename) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    const char* app_data_dir = APPS_DATA_PATH "/" ALIAS_CACHE_TEST_APPID;
    const char* app_data_dir_bak = APPS_DATA_PATH "/" ALIAS_CACHE_TEST_APPID "_bak";

    storage_simply_remove_recursive(storage, app_data_dir);
    storage_simply_remove_recursive(storage, app_data_dir_bak);

    // Populate /data cache for isolated appid
    AliasDataWorkerCtx ctx = {.run_repeated = false, .result = false};
    FuriThread* thread =
        furi_thread_alloc_ex("AliasCacheInvUT", 2048, storage_alias_data_worker, &ctx);
    furi_thread_set_appid(thread, ALIAS_CACHE_TEST_APPID);
    furi_thread_start(thread);
    furi_thread_join(thread);
    furi_thread_free(thread);
    mu_check(ctx.result);
    mu_check(furi_string_equal_str(storage->cached_apps_data_appid, ALIAS_CACHE_TEST_APPID));

    // Remove with different case + trailing slash must invalidate cached_apps_data_appid
    mu_assert_int_eq(
        FSE_OK, storage_common_remove(storage, EXT_PATH("APPS_DATA/-_ALIAS_CACHE_UT_-/")));
    mu_check(furi_string_empty(storage->cached_apps_data_appid));

    // Recreate via /data and test rename invalidation
    thread = furi_thread_alloc_ex("AliasCacheInvUT2", 2048, storage_alias_data_worker, &ctx);
    furi_thread_set_appid(thread, ALIAS_CACHE_TEST_APPID);
    furi_thread_start(thread);
    furi_thread_join(thread);
    furi_thread_free(thread);
    mu_check(furi_string_equal_str(storage->cached_apps_data_appid, ALIAS_CACHE_TEST_APPID));

    mu_assert_int_eq(
        FSE_OK,
        storage_common_rename(
            storage, EXT_PATH("Apps_Data/" ALIAS_CACHE_TEST_APPID "/"), app_data_dir_bak));
    mu_check(furi_string_empty(storage->cached_apps_data_appid));
    storage_simply_remove_recursive(storage, app_data_dir_bak);

    // Test /ext/.int rename and remove invalidation while preserving existing user /ext/.int
    const char* int_dir = EXT_PATH(STORAGE_INTERNAL_DIR_NAME);
    const char* int_dir_bak = ALIAS_CACHE_TEST_INT_BACKUP;

    FuriString* int_probe = furi_string_alloc_set("/int/probe");
    storage_common_resolve_path_and_ensure_app_directory(storage, int_probe);
    mu_check(storage->int_dir_exists);

    bool had_existing_int = (storage_common_rename(storage, int_dir, int_dir_bak) == FSE_OK);
    if(had_existing_int) {
        mu_check(!storage->int_dir_exists);

        // Recreate empty /ext/.int, then remove with uppercase + trailing slash
        furi_string_set_str(int_probe, "/int/probe");
        storage_common_resolve_path_and_ensure_app_directory(storage, int_probe);
        mu_check(storage->int_dir_exists);
        mu_check(storage_dir_exists(storage, int_dir));

        mu_assert_int_eq(FSE_OK, storage_common_remove(storage, EXT_PATH(".INT/")));
        mu_check(!storage->int_dir_exists);

        // Restore original /ext/.int
        mu_assert_int_eq(FSE_OK, storage_common_rename(storage, int_dir_bak, int_dir));
    }

    furi_string_free(int_probe);
    furi_record_close(RECORD_STORAGE);
}

MU_TEST(test_storage_alias_cache_sd_remount) {
    Storage* storage = furi_record_open(RECORD_STORAGE);

    FuriString* int_probe = furi_string_alloc_set("/int/probe");
    storage_common_resolve_path_and_ensure_app_directory(storage, int_probe);
    mu_check(storage->int_dir_exists);

    const uint32_t gen_before = storage->storage[ST_EXT].mount_generation;
    if(storage_sd_unmount(storage) == FSE_OK) {
        mu_check(storage->storage[ST_EXT].mount_generation > gen_before);
        mu_assert_int_eq(FSE_OK, storage_sd_mount(storage));
        mu_check(storage->storage[ST_EXT].mount_generation >= gen_before + 2);

        storage_alias_spy_install(storage);

        furi_string_set_str(int_probe, "/int/probe");
        storage_common_resolve_path_and_ensure_app_directory(storage, int_probe);
        mu_assert_int_eq(1, alias_stat_spy.int_dir_stat_calls);
        mu_check(storage->int_dir_exists);

        furi_string_set_str(int_probe, "/int/probe");
        storage_common_resolve_path_and_ensure_app_directory(storage, int_probe);
        mu_assert_int_eq(1, alias_stat_spy.int_dir_stat_calls);

        storage_alias_spy_uninstall(storage);
    }

    furi_string_free(int_probe);
    furi_record_close(RECORD_STORAGE);
}

MU_TEST_SUITE(test_storage_alias_cache) {
    MU_SUITE_CONFIGURE(NULL, &storage_alias_teardown);
    MU_RUN_TEST(test_storage_alias_cache_readonly_and_repeated);
    MU_RUN_TEST(test_storage_alias_cache_invalidation_remove_rename);
    MU_RUN_TEST(test_storage_alias_cache_sd_remount);
}

int run_minunit_test_storage(void) {
    MU_RUN_SUITE(storage_file);
    MU_RUN_SUITE(storage_file_64k);
    MU_RUN_SUITE(storage_dir);
    MU_RUN_SUITE(storage_rename);
    MU_RUN_SUITE(test_data_path);
    MU_RUN_SUITE(test_storage_common);
    MU_RUN_SUITE(test_storage_get_next_filename);
    MU_RUN_SUITE(test_md5_calc_suite);
    MU_RUN_SUITE(test_storage_alias_cache);
    return MU_EXIT_CODE;
}

TEST_API_DEFINE(run_minunit_test_storage)
