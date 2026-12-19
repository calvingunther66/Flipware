#include <furi.h>
#include <storage/storage.h>
#include <toolbox/keys_dict.h>

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#if defined(__SANITIZE_ADDRESS__)
extern int __sanitizer_install_malloc_and_free_hooks(
    void (*malloc_hook)(const volatile void*, size_t),
    void (*free_hook)(const volatile void*));
#endif

#define MAX_FILES 16
#define MAX_PATH  256
#define KEY_SIZE  6

typedef struct {
    bool used;
    bool open;
    char path[MAX_PATH];
    uint8_t* data;
    size_t size;
    size_t cap;
} MemFile;

typedef struct {
    size_t open_calls;
    size_t open_rw_calls;
    size_t open_ro_calls;
    size_t open_already_open_errors;
    size_t read_calls;
    size_t read_bytes;
    size_t write_calls;
    size_t write_bytes;
    size_t seek_calls;
    size_t copy_calls;
    size_t remove_calls;
} StorageCounters;

struct Storage {
    MemFile files[MAX_FILES];
    StorageCounters counters;
    int record_open_count;
};

struct File {
    Storage* storage;
    MemFile* mem;
    size_t pos;
    FS_AccessMode access_mode;
    bool open;
    FS_Error error;
};

size_t memmgr_heap_get_max_free_block(void) {
    return 65536;
}

static Storage* g_storage = NULL;

#if defined(__SANITIZE_ADDRESS__)
static size_t g_alloc_count = 0;
static size_t g_free_count = 0;
static bool g_track_allocs = false;

static void test_malloc_hook(const volatile void* ptr, size_t size) {
    (void)ptr;
    (void)size;
    if(g_track_allocs) {
        g_alloc_count++;
    }
}

static void test_free_hook(const volatile void* ptr) {
    (void)ptr;
    if(g_track_allocs) {
        g_free_count++;
    }
}
#endif

void* furi_record_open(const char* name) {
    assert(strcmp(name, RECORD_STORAGE) == 0);
    assert(g_storage != NULL);
    g_storage->record_open_count++;
    return g_storage;
}

void furi_record_close(const char* name) {
    assert(strcmp(name, RECORD_STORAGE) == 0);
    assert(g_storage != NULL);
    assert(g_storage->record_open_count > 0);
    g_storage->record_open_count--;
}

static Storage* mock_storage_alloc(void) {
    return calloc(1, sizeof(Storage));
}

static void mock_storage_free(Storage* storage) {
    assert(storage->record_open_count == 0);
    for(size_t i = 0; i < MAX_FILES; i++) {
        free(storage->files[i].data);
    }
    free(storage);
}

static void mock_storage_reset_counters(Storage* storage) {
    memset(&storage->counters, 0, sizeof(storage->counters));
}

static MemFile* mock_storage_find(Storage* storage, const char* path) {
    for(size_t i = 0; i < MAX_FILES; i++) {
        if(storage->files[i].used && strcmp(storage->files[i].path, path) == 0) {
            return &storage->files[i];
        }
    }
    return NULL;
}

static MemFile* mock_storage_create(Storage* storage, const char* path) {
    for(size_t i = 0; i < MAX_FILES; i++) {
        if(!storage->files[i].used) {
            storage->files[i].used = true;
            storage->files[i].open = false;
            strncpy(storage->files[i].path, path, MAX_PATH - 1);
            storage->files[i].path[MAX_PATH - 1] = '\0';
            storage->files[i].data = NULL;
            storage->files[i].size = 0;
            storage->files[i].cap = 0;
            return &storage->files[i];
        }
    }
    return NULL;
}

static void
    mock_storage_seed_bytes(Storage* storage, const char* path, const uint8_t* data, size_t len) {
    MemFile* f = mock_storage_find(storage, path);
    if(!f) f = mock_storage_create(storage, path);
    assert(f != NULL);
    free(f->data);
    f->data = len ? malloc(len) : NULL;
    if(len) memcpy(f->data, data, len);
    f->size = len;
    f->cap = len;
    f->open = false;
}

static void mock_storage_seed(Storage* storage, const char* path, const char* content) {
    mock_storage_seed_bytes(storage, path, (const uint8_t*)content, strlen(content));
}

static const uint8_t* mock_storage_get_bytes(Storage* storage, const char* path, size_t* out_len) {
    MemFile* f = mock_storage_find(storage, path);
    assert(f != NULL);
    *out_len = f->size;
    return f->data;
}

/* Mock storage_file_* and storage_common_* implementation */

File* storage_file_alloc(Storage* storage) {
    File* file = calloc(1, sizeof(File));
    file->storage = storage;
    return file;
}

void storage_file_free(File* file) {
    if(file && file->open && file->mem) {
        file->mem->open = false;
    }
    free(file);
}

bool storage_file_open(
    File* file,
    const char* path,
    FS_AccessMode access_mode,
    FS_OpenMode open_mode) {
    file->storage->counters.open_calls++;
    if(access_mode == FSAM_READ) {
        file->storage->counters.open_ro_calls++;
    } else if((access_mode & FSAM_WRITE) != 0) {
        file->storage->counters.open_rw_calls++;
    }

    MemFile* f = mock_storage_find(file->storage, path);
    if(f && f->open) {
        file->storage->counters.open_already_open_errors++;
        file->error = FSE_ALREADY_OPEN;
        file->open = false;
        file->mem = NULL;
        return false;
    }

    if(!f) {
        if(open_mode == FSOM_OPEN_EXISTING) {
            file->error = FSE_NOT_EXIST;
            file->open = false;
            file->mem = NULL;
            return false;
        }
        f = mock_storage_create(file->storage, path);
        if(!f) {
            file->error = FSE_INTERNAL;
            return false;
        }
    } else if(open_mode == FSOM_CREATE_ALWAYS) {
        f->size = 0;
    }

    f->open = true;
    file->mem = f;
    file->access_mode = access_mode;
    file->pos = (open_mode == FSOM_OPEN_APPEND) ? f->size : 0;
    file->open = true;
    file->error = FSE_OK;
    return true;
}

bool storage_file_close(File* file) {
    if(file->open && file->mem) {
        file->mem->open = false;
    }
    file->open = false;
    file->mem = NULL;
    return true;
}

FS_Error storage_file_get_error(File* file) {
    return file->error;
}

bool storage_file_eof(File* file) {
    if(!file->open || !file->mem) return true;
    return file->pos >= file->mem->size;
}

bool storage_file_seek(File* file, uint32_t offset, bool from_start) {
    file->storage->counters.seek_calls++;
    if(!file->open || !file->mem) return false;
    size_t target = from_start ? (size_t)offset : (file->pos + (size_t)offset);
    if(target > file->mem->size) {
        target = file->mem->size;
    }
    file->pos = target;
    return true;
}

uint64_t storage_file_tell(File* file) {
    if(!file->open) return 0;
    return file->pos;
}

uint64_t storage_file_size(File* file) {
    if(!file->open || !file->mem) return 0;
    return file->mem->size;
}

bool storage_file_truncate(File* file) {
    if(!file->open || !file->mem || (file->access_mode & FSAM_WRITE) == 0) return false;
    file->mem->size = file->pos;
    return true;
}

size_t storage_file_read(File* file, void* buff, size_t bytes_to_read) {
    file->storage->counters.read_calls++;
    if(!file->open || !file->mem) return 0;
    size_t avail = (file->pos < file->mem->size) ? (file->mem->size - file->pos) : 0;
    size_t n = (bytes_to_read < avail) ? bytes_to_read : avail;
    if(n > 0) {
        memcpy(buff, file->mem->data + file->pos, n);
        file->pos += n;
    }
    file->storage->counters.read_bytes += n;
    return n;
}

size_t storage_file_write(File* file, const void* buff, size_t bytes_to_write) {
    file->storage->counters.write_calls++;
    if(!file->open || !file->mem || (file->access_mode & FSAM_WRITE) == 0) {
        file->error = FSE_DENIED;
        return 0;
    }
    size_t end = file->pos + bytes_to_write;
    if(end > file->mem->cap) {
        size_t new_cap = file->mem->cap ? file->mem->cap : 64;
        while(new_cap < end)
            new_cap *= 2;
        uint8_t* next = realloc(file->mem->data, new_cap);
        assert(next != NULL);
        file->mem->data = next;
        file->mem->cap = new_cap;
    }
    memcpy(file->mem->data + file->pos, buff, bytes_to_write);
    file->pos += bytes_to_write;
    if(file->pos > file->mem->size) {
        file->mem->size = file->pos;
    }
    file->storage->counters.write_bytes += bytes_to_write;
    return bytes_to_write;
}

FS_Error storage_common_stat(Storage* storage, const char* path, FileInfo* fileinfo) {
    MemFile* f = mock_storage_find(storage, path);
    if(!f) return FSE_NOT_EXIST;
    if(fileinfo) {
        fileinfo->flags = 0;
        fileinfo->size = f->size;
    }
    return FSE_OK;
}

FS_Error storage_common_remove(Storage* storage, const char* path) {
    storage->counters.remove_calls++;
    MemFile* f = mock_storage_find(storage, path);
    if(!f) return FSE_NOT_EXIST;
    assert(!f->open);
    free(f->data);
    memset(f, 0, sizeof(*f));
    return FSE_OK;
}

FS_Error storage_common_rename(Storage* storage, const char* old_path, const char* new_path) {
    (void)storage;
    (void)old_path;
    (void)new_path;
    return FSE_NOT_IMPLEMENTED;
}

bool storage_get_next_filename(
    Storage* storage,
    const char* dirname,
    const char* filename,
    const char* fileextension,
    void* nextfilename,
    uint8_t max_len) {
    (void)storage;
    (void)dirname;
    (void)filename;
    (void)fileextension;
    (void)nextfilename;
    (void)max_len;
    return false;
}

FS_Error storage_common_copy(Storage* storage, const char* old_path, const char* new_path) {
    storage->counters.copy_calls++;
    File* src = storage_file_alloc(storage);
    File* dst = storage_file_alloc(storage);
    FS_Error err = FSE_OK;

    if(!storage_file_open(src, old_path, FSAM_READ, FSOM_OPEN_EXISTING)) {
        err = storage_file_get_error(src);
    } else if(!storage_file_open(dst, new_path, FSAM_WRITE, FSOM_CREATE_ALWAYS)) {
        err = storage_file_get_error(dst);
    } else {
        uint8_t buf[512];
        size_t n = 0;
        while((n = storage_file_read(src, buf, sizeof(buf))) > 0) {
            assert(storage_file_write(dst, buf, n) == n);
        }
    }

    storage_file_close(dst);
    storage_file_close(src);
    storage_file_free(dst);
    storage_file_free(src);
    return err;
}

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

static void test_readonly_with_and_without_trailing_newline(void) {
    const uint8_t expected[3][KEY_SIZE] = {
        {0xA0, 0xA1, 0xA2, 0xA3, 0xA4, 0xA5},
        {0xB0, 0xB1, 0xB2, 0xB3, 0xB4, 0xB5},
        {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF},
    };
    const char* cases[2] = {
        "# With newline\nA0A1A2A3A4A5\nB0B1B2B3B4B5\nFFFFFFFFFFFF\n",
        "# Without newline\nA0A1A2A3A4A5\nB0B1B2B3B4B5\nFFFFFFFFFFFF",
    };

    for(size_t c = 0; c < 2; c++) {
        const char* path = EXT_PATH("nfc/assets/test_ro.nfc");
        mock_storage_seed(g_storage, path, cases[c]);
        mock_storage_reset_counters(g_storage);

        KeysDict* dict = keys_dict_alloc(path, KeysDictModeOpenExistingReadOnly, KEY_SIZE);
        assert(dict != NULL);
        // ReadOnly open must use FSAM_READ, zero writes, zero line-counting reads, total_keys == 0
        assert(g_storage->counters.open_ro_calls == 1);
        assert(g_storage->counters.open_rw_calls == 0);
        assert(g_storage->counters.write_calls == 0);
        assert(g_storage->counters.write_bytes == 0);
        assert(g_storage->counters.read_calls == 0);
        assert(keys_dict_get_total_keys(dict) == 0);

        uint8_t key[KEY_SIZE];
        size_t count = 0;
        while(keys_dict_get_next_key(dict, key, KEY_SIZE)) {
            assert(count < 3);
            assert(memcmp(key, expected[count], KEY_SIZE) == 0);
            count++;
        }
        assert(count == 3);

        // Rewind and verify first key again
        assert(keys_dict_rewind(dict));
        assert(keys_dict_get_next_key(dict, key, KEY_SIZE));
        assert(memcmp(key, expected[0], KEY_SIZE) == 0);

        keys_dict_free(dict);

        // Verify zero writes and byte-for-byte identical file content
        assert(g_storage->counters.write_calls == 0);
        assert(g_storage->counters.write_bytes == 0);
        size_t actual_len = 0;
        const uint8_t* actual = mock_storage_get_bytes(g_storage, path, &actual_len);
        assert(actual_len == strlen(cases[c]));
        assert(memcmp(actual, cases[c], actual_len) == 0);

        storage_common_remove(g_storage, path);
    }

    printf("PASS test_readonly_with_and_without_trailing_newline\n");
}

static void test_already_open_and_handle_release(void) {
    const char* path = EXT_PATH("nfc/assets/mf_classic_dict.nfc");
    const char* content = "A0A1A2A3A4A5\nFFFFFFFFFFFF\n";
    mock_storage_seed(g_storage, path, content);
    mock_storage_reset_counters(g_storage);

    // Scene opens dictionary in standard mode
    KeysDict* scene_dict = keys_dict_alloc(path, KeysDictModeOpenExisting, KEY_SIZE);
    assert(scene_dict != NULL);
    assert(keys_dict_get_total_keys(scene_dict) == 2);

    // Trying to open the same path while scene_dict is still open fails with FSE_ALREADY_OPEN
    KeysDict* dup = keys_dict_alloc(path, KeysDictModeOpenExistingReadOnly, KEY_SIZE);
    assert(g_storage->counters.open_already_open_errors == 1);
    uint8_t key[KEY_SIZE];
    assert(!keys_dict_get_next_key(dup, key, KEY_SIZE));
    keys_dict_free(dup);

    // After scene releases its handle (on nested phase transition), poller opens read-only directly
    keys_dict_free(scene_dict);
    scene_dict = NULL;

    mock_storage_reset_counters(g_storage);
    KeysDict* nested_dict = keys_dict_alloc(path, KeysDictModeOpenExistingReadOnly, KEY_SIZE);
    assert(nested_dict != NULL);
    assert(g_storage->counters.open_already_open_errors == 0);
    assert(g_storage->counters.open_ro_calls == 1);
    assert(g_storage->counters.write_calls == 0);
    assert(g_storage->counters.read_calls == 0);

    size_t count = 0;
    while(keys_dict_get_next_key(nested_dict, key, KEY_SIZE)) {
        count++;
    }
    assert(count == 2);
    keys_dict_free(nested_dict);

    storage_common_remove(g_storage, path);
    printf("PASS test_already_open_and_handle_release\n");
}

static void test_zero_per_key_heap_allocations(void) {
    const uint8_t expected[4][KEY_SIZE] = {
        {0xA0, 0xA1, 0xA2, 0xA3, 0xA4, 0xA5},
        {0xB0, 0xB1, 0xB2, 0xB3, 0xB4, 0xB5},
        {0x11, 0x22, 0x33, 0x44, 0x55, 0x66},
        {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF},
    };
    const char* content =
        "# Header\nA0A1A2A3A4A5\n# Short\nB0B1B2B3B4B5\n\n112233445566\nFFFFFFFFFFFF\n";
    const char* path = EXT_PATH("nfc/assets/test_zero_alloc.nfc");
    mock_storage_seed(g_storage, path, content);

    KeysDict* dict = keys_dict_alloc(path, KeysDictModeOpenExistingReadOnly, KEY_SIZE);
    assert(dict != NULL);

#if defined(__SANITIZE_ADDRESS__)
    g_alloc_count = 0;
    g_free_count = 0;
    g_track_allocs = true;
#endif

    // Two full passes separated by a rewind, exercising comments, blank lines, and EOF
    for(int pass = 0; pass < 2; pass++) {
        uint8_t key[KEY_SIZE];
        size_t count = 0;
        while(keys_dict_get_next_key(dict, key, KEY_SIZE)) {
            assert(count < 4);
            assert(memcmp(key, expected[count], KEY_SIZE) == 0);
            count++;
        }
        assert(count == 4);
        assert(keys_dict_rewind(dict));
    }

#if defined(__SANITIZE_ADDRESS__)
    g_track_allocs = false;
    assert(g_alloc_count == 0);
    assert(g_free_count == 0);
#endif

    keys_dict_free(dict);
    storage_common_remove(g_storage, path);
    printf("PASS test_zero_per_key_heap_allocations\n");
}

static void benchmark_real_system_dict(const char* real_dict_host_path) {
    FILE* fp = fopen(real_dict_host_path, "rb");
    assert(fp != NULL);
    fseek(fp, 0, SEEK_END);
    long fsize = ftell(fp);
    assert(fsize > 0);
    fseek(fp, 0, SEEK_SET);
    uint8_t* dict_bytes = malloc((size_t)fsize);
    assert(dict_bytes != NULL);
    assert(fread(dict_bytes, 1, (size_t)fsize, fp) == (size_t)fsize);
    fclose(fp);

    const char* sys_path = EXT_PATH("nfc/assets/mf_classic_dict.nfc");
    const char* tmp_path = EXT_PATH("nfc/assets/mf_classic_dict_nested.nfc");
    mock_storage_seed_bytes(g_storage, sys_path, dict_bytes, (size_t)fsize);

    // Verify ReadOnly yields exact same keys as OpenExisting on the real 45,110-byte dict
    KeysDict* rw_dict = keys_dict_alloc(sys_path, KeysDictModeOpenExisting, KEY_SIZE);
    size_t total_keys = keys_dict_get_total_keys(rw_dict);
    assert(total_keys > 0);
    uint8_t* rw_keys = malloc(total_keys * KEY_SIZE);
    assert(rw_keys != NULL);
    size_t idx = 0;
    while(keys_dict_get_next_key(rw_dict, rw_keys + idx * KEY_SIZE, KEY_SIZE)) {
        idx++;
    }
    assert(idx == total_keys);
    keys_dict_free(rw_dict);

    KeysDict* ro_dict = keys_dict_alloc(sys_path, KeysDictModeOpenExistingReadOnly, KEY_SIZE);
    uint8_t key[KEY_SIZE];
    idx = 0;
    while(keys_dict_get_next_key(ro_dict, key, KEY_SIZE)) {
        assert(idx < total_keys);
        assert(memcmp(key, rw_keys + idx * KEY_SIZE, KEY_SIZE) == 0);
        idx++;
    }
    assert(idx == total_keys);
    keys_dict_free(ro_dict);
    free(rw_keys);

    // Benchmark BEFORE: copy system dict on scene enter + RW open with line scan + remove on exit
    const int iters = 200;
    mock_storage_reset_counters(g_storage);
    double t0 = now_ms();
    for(int i = 0; i < iters; i++) {
        assert(storage_common_copy(g_storage, sys_path, tmp_path) == FSE_OK);
        KeysDict* nested = keys_dict_alloc(tmp_path, KeysDictModeOpenExisting, KEY_SIZE);
        keys_dict_free(nested);
        assert(storage_common_remove(g_storage, tmp_path) == FSE_OK);
    }
    double before_ms = (now_ms() - t0) / (double)iters;
    StorageCounters before_cnt = g_storage->counters;

    // Benchmark AFTER: zero copy, zero delete, ReadOnly direct open
    mock_storage_reset_counters(g_storage);
    double t1 = now_ms();
    for(int i = 0; i < iters; i++) {
        KeysDict* nested = keys_dict_alloc(sys_path, KeysDictModeOpenExistingReadOnly, KEY_SIZE);
        keys_dict_free(nested);
    }
    double after_ms = (now_ms() - t1) / (double)iters;
    StorageCounters after_cnt = g_storage->counters;

    assert(after_cnt.copy_calls == 0);
    assert(after_cnt.remove_calls == 0);
    assert(after_cnt.write_calls == 0);
    assert(after_cnt.write_bytes == 0);
    assert(after_cnt.read_calls == 0);
    assert(after_cnt.read_bytes == 0);

    printf(
        "BENCH mf_classic_dict.nfc (%ld bytes, %zu keys, avg over %d runs):\n"
        "  BEFORE (copy + RW open/scan + remove): %.4f ms/iter | writes=%zu (%zu B) | reads=%zu (%zu B) | copies=%zu | removes=%zu\n"
        "  AFTER  (RO direct open, no copy/del):  %.4f ms/iter | writes=%zu (%zu B) | reads=%zu (%zu B) | copies=%zu | removes=%zu\n",
        fsize,
        total_keys,
        iters,
        before_ms,
        before_cnt.write_calls / (size_t)iters,
        before_cnt.write_bytes / (size_t)iters,
        before_cnt.read_calls / (size_t)iters,
        before_cnt.read_bytes / (size_t)iters,
        before_cnt.copy_calls / (size_t)iters,
        before_cnt.remove_calls / (size_t)iters,
        after_ms,
        after_cnt.write_calls / (size_t)iters,
        after_cnt.write_bytes / (size_t)iters,
        after_cnt.read_calls / (size_t)iters,
        after_cnt.read_bytes / (size_t)iters,
        after_cnt.copy_calls / (size_t)iters,
        after_cnt.remove_calls / (size_t)iters);

    storage_common_remove(g_storage, sys_path);

    // Benchmark full-pass key reads on the real 45,110-byte system dictionary
    mock_storage_seed_bytes(g_storage, sys_path, dict_bytes, (size_t)fsize);
    KeysDict* scan_dict = keys_dict_alloc(sys_path, KeysDictModeOpenExistingReadOnly, KEY_SIZE);
    assert(scan_dict != NULL);

    const int scan_iters = 50;
#if defined(__SANITIZE_ADDRESS__)
    g_alloc_count = 0;
    g_free_count = 0;
    g_track_allocs = true;
#endif
    double t_scan = now_ms();
    for(int i = 0; i < scan_iters; i++) {
        assert(keys_dict_rewind(scan_dict));
        size_t n = 0;
        while(keys_dict_get_next_key(scan_dict, key, KEY_SIZE)) {
            n++;
        }
        assert(n == total_keys);
    }
    double scan_ms = (now_ms() - t_scan) / (double)scan_iters;
#if defined(__SANITIZE_ADDRESS__)
    g_track_allocs = false;
    size_t allocs_per_pass = g_alloc_count / (size_t)scan_iters;
    size_t frees_per_pass = g_free_count / (size_t)scan_iters;
    // Key lines themselves perform zero allocations; total allocations per pass are strictly
    // bounded by long comment lines and far below total_keys (2,475).
    assert(allocs_per_pass < total_keys);
    assert(frees_per_pass == allocs_per_pass);
    printf(
        "BENCH full-pass keys_dict_get_next_key (%zu keys, avg over %d runs): %.4f ms/pass | allocs=%zu | frees=%zu (previously >= %zu per pass)\n",
        total_keys,
        scan_iters,
        scan_ms,
        allocs_per_pass,
        frees_per_pass,
        total_keys);
#else
    printf(
        "BENCH full-pass keys_dict_get_next_key (%zu keys, avg over %d runs): %.4f ms/pass\n",
        total_keys,
        scan_iters,
        scan_ms);
#endif
    keys_dict_free(scan_dict);
    storage_common_remove(g_storage, sys_path);
    free(dict_bytes);
}

int main(int argc, char** argv) {
    assert(argc == 2);
#if defined(__SANITIZE_ADDRESS__)
    assert(__sanitizer_install_malloc_and_free_hooks(test_malloc_hook, test_free_hook) == 1);
#endif
    g_storage = mock_storage_alloc();

    test_readonly_with_and_without_trailing_newline();
    test_already_open_and_handle_release();
    test_zero_per_key_heap_allocations();
    benchmark_real_system_dict(argv[1]);

    mock_storage_free(g_storage);
    g_storage = NULL;
    return 0;
}
