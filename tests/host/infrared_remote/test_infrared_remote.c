#include <applications/main/infrared/infrared_remote.h>
#include <core/memmgr_heap.h>
#include <flipper_format/flipper_format.h>
#include <furi.h>
#include <infrared.h>
#include <infrared_transmit.h>
#include <storage/storage.h>

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define MAX_FILES     16
#define MAX_PATH      160
#define BENCH_SIGNALS 50

typedef struct {
    bool used;
    char path[MAX_PATH];
    uint8_t* data;
    size_t size;
    size_t cap;
} MemFile;

typedef struct {
    size_t open_calls;
    size_t swp_opens;
    size_t read_calls;
    size_t bytes_read;
    size_t write_calls;
    size_t bytes_written;
    size_t seek_calls;
    size_t rename_calls;
    size_t remove_calls;
} StorageCounters;

struct Storage {
    MemFile files[MAX_FILES];
    StorageCounters counters;
    size_t active_open_files;
    int fail_write_after; /* 0 = disabled, >0 = fail on Nth write call */
    int fail_read_after; /* 0 = disabled, >0 = fail on Nth read call */
    bool fail_next_rename;
};

struct File {
    Storage* storage;
    MemFile* mem;
    size_t pos;
    bool open;
    FS_AccessMode access_mode;
    FS_Error error;
};

static Storage* g_storage = NULL;

size_t memmgr_heap_get_max_free_block(void) {
    return 65536;
}

void infrared_send(const InfraredMessage* message, int times) {
    (void)message;
    (void)times;
}

void infrared_send_raw_ext(
    const uint32_t timings[],
    uint32_t timings_cnt,
    bool start_from_mark,
    uint32_t frequency,
    float duty_cycle) {
    (void)timings;
    (void)timings_cnt;
    (void)start_from_mark;
    (void)frequency;
    (void)duty_cycle;
}

void* furi_record_open(const char* name) {
    assert(strcmp(name, RECORD_STORAGE) == 0);
    assert(g_storage != NULL);
    return g_storage;
}

void furi_record_close(const char* name) {
    assert(strcmp(name, RECORD_STORAGE) == 0);
}

static Storage* mock_storage_alloc(void) {
    return calloc(1, sizeof(Storage));
}

static void mock_storage_free(Storage* storage) {
    assert(storage->active_open_files == 0);
    for(size_t i = 0; i < MAX_FILES; i++) {
        free(storage->files[i].data);
    }
    free(storage);
}

static void mock_storage_reset_counters(Storage* storage) {
    memset(&storage->counters, 0, sizeof(storage->counters));
}

static void mock_storage_clear_faults(Storage* storage) {
    storage->fail_write_after = 0;
    storage->fail_read_after = 0;
    storage->fail_next_rename = false;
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

static size_t mock_storage_count_swp_files(Storage* storage) {
    size_t count = 0;
    for(size_t i = 0; i < MAX_FILES; i++) {
        if(storage->files[i].used && strstr(storage->files[i].path, ".swp") != NULL) {
            count++;
        }
    }
    return count;
}

static void mock_storage_seed(Storage* storage, const char* path, const char* content) {
    MemFile* f = mock_storage_find(storage, path);
    if(!f) f = mock_storage_create(storage, path);
    assert(f != NULL);
    const size_t len = strlen(content);
    free(f->data);
    f->data = len ? malloc(len) : NULL;
    if(len) memcpy(f->data, content, len);
    f->size = len;
    f->cap = len;
}

/* Mock storage_file_* and storage_common_* implementation */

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
    file->storage->counters.open_calls++;
    if(strstr(path, ".swp") != NULL) {
        file->storage->counters.swp_opens++;
    }

    MemFile* f = mock_storage_find(file->storage, path);
    if(open_mode == FSOM_OPEN_EXISTING) {
        if(!f) {
            file->error = FSE_NOT_EXIST;
            return false;
        }
        file->pos = 0;
    } else if(open_mode == FSOM_CREATE_ALWAYS) {
        if(!f) f = mock_storage_create(file->storage, path);
        assert(f != NULL);
        f->size = 0;
        file->pos = 0;
    } else if(open_mode == FSOM_OPEN_APPEND) {
        if(!f) f = mock_storage_create(file->storage, path);
        assert(f != NULL);
        file->pos = f->size;
    } else if(open_mode == FSOM_CREATE_NEW) {
        if(f) {
            file->error = FSE_EXIST;
            return false;
        }
        f = mock_storage_create(file->storage, path);
        assert(f != NULL);
        file->pos = 0;
    } else {
        if(!f) f = mock_storage_create(file->storage, path);
        assert(f != NULL);
        file->pos = 0;
    }

    if(!file->open) {
        file->storage->active_open_files++;
    }
    file->mem = f;
    file->open = true;
    file->access_mode = access_mode;
    file->error = FSE_OK;
    return true;
}

bool storage_file_close(File* file) {
    if(file->open) {
        assert(file->storage->active_open_files > 0);
        file->storage->active_open_files--;
    }
    file->open = false;
    file->mem = NULL;
    file->pos = 0;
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
    size_t target = from_start ? offset : (file->pos + offset);
    if(target > file->mem->size) target = file->mem->size;
    file->pos = target;
    return true;
}

uint64_t storage_file_tell(File* file) {
    if(!file->open || !file->mem) return 0;
    return file->pos;
}

uint64_t storage_file_size(File* file) {
    if(!file->open || !file->mem) return 0;
    return file->mem->size;
}

bool storage_file_truncate(File* file) {
    if(!file->open || !file->mem) return false;
    file->mem->size = file->pos;
    return true;
}

size_t storage_file_read(File* file, void* buff, size_t bytes_to_read) {
    file->storage->counters.read_calls++;
    if(!file->open || !file->mem) return 0;
    if(file->storage->fail_read_after != 0) {
        if(file->storage->fail_read_after > 0) {
            file->storage->fail_read_after--;
            if(file->storage->fail_read_after == 0) {
                file->storage->fail_read_after = -1;
            }
        }
        if(file->storage->fail_read_after < 0) {
            file->error = FSE_INTERNAL;
            return 0;
        }
    }
    if(file->pos >= file->mem->size) return 0;
    size_t avail = file->mem->size - file->pos;
    size_t n = bytes_to_read < avail ? bytes_to_read : avail;
    memcpy(buff, file->mem->data + file->pos, n);
    file->pos += n;
    file->storage->counters.bytes_read += n;
    return n;
}

size_t storage_file_write(File* file, const void* buff, size_t bytes_to_write) {
    file->storage->counters.write_calls++;
    if(!file->open || !file->mem) return 0;
    if(file->storage->fail_write_after != 0) {
        if(file->storage->fail_write_after > 0) {
            file->storage->fail_write_after--;
            if(file->storage->fail_write_after == 0) {
                file->storage->fail_write_after = -1;
            }
        }
        if(file->storage->fail_write_after < 0) {
            file->error = FSE_INTERNAL;
            return 0;
        }
    }
    size_t end = file->pos + bytes_to_write;
    if(end > file->mem->cap) {
        size_t new_cap = file->mem->cap ? file->mem->cap * 2 : 1024;
        while(new_cap < end)
            new_cap *= 2;
        file->mem->data = realloc(file->mem->data, new_cap);
        assert(file->mem->data != NULL);
        file->mem->cap = new_cap;
    }
    memcpy(file->mem->data + file->pos, buff, bytes_to_write);
    file->pos = end;
    if(end > file->mem->size) file->mem->size = end;
    file->storage->counters.bytes_written += bytes_to_write;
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
    free(f->data);
    memset(f, 0, sizeof(*f));
    return FSE_OK;
}

FS_Error storage_common_rename(Storage* storage, const char* old_path, const char* new_path) {
    storage->counters.rename_calls++;
    if(storage->fail_next_rename) {
        storage->fail_next_rename = false;
        return FSE_INTERNAL;
    }
    MemFile* src = mock_storage_find(storage, old_path);
    if(!src) return FSE_NOT_EXIST;
    MemFile* dst = mock_storage_find(storage, new_path);
    if(dst && dst != src) {
        free(dst->data);
        memset(dst, 0, sizeof(*dst));
    }
    strncpy(src->path, new_path, MAX_PATH - 1);
    src->path[MAX_PATH - 1] = '\0';
    return FSE_OK;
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

/* Signal helpers */

static uint64_t now_us(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000ULL + (uint64_t)ts.tv_nsec / 1000ULL;
}

static void make_parsed_signal(InfraredSignal* sig, uint32_t address, uint32_t command) {
    InfraredMessage msg = {
        .protocol = InfraredProtocolNEC,
        .address = address & 0xFF,
        .command = command & 0xFF,
        .repeat = false,
    };
    infrared_signal_set_message(sig, &msg);
}

static void make_raw_signal(InfraredSignal* sig, uint32_t seed, size_t timings_count) {
    uint32_t* timings = malloc(sizeof(uint32_t) * timings_count);
    assert(timings != NULL);
    for(size_t i = 0; i < timings_count; i++) {
        timings[i] = 300 + ((seed * 37 + (uint32_t)i * 13) % 4500);
    }
    infrared_signal_set_raw_signal(sig, timings, timings_count, 38000, 0.33f);
    free(timings);
}

static void assert_signals_equal(const InfraredSignal* a, const InfraredSignal* b) {
    assert(infrared_signal_is_raw(a) == infrared_signal_is_raw(b));
    if(infrared_signal_is_raw(a)) {
        const InfraredRawSignal* ra = infrared_signal_get_raw_signal(a);
        const InfraredRawSignal* rb = infrared_signal_get_raw_signal(b);
        assert(ra->frequency == rb->frequency);
        assert(fabsf(ra->duty_cycle - rb->duty_cycle) < 0.001f);
        assert(ra->timings_size == rb->timings_size);
        for(size_t i = 0; i < ra->timings_size; i++) {
            assert(ra->timings[i] == rb->timings[i]);
        }
    } else {
        const InfraredMessage* ma = infrared_signal_get_message(a);
        const InfraredMessage* mb = infrared_signal_get_message(b);
        assert(ma->protocol == mb->protocol);
        assert(ma->address == mb->address);
        assert(ma->command == mb->command);
    }
}

/* Expected model for verifying every index after mutations */
typedef struct {
    char name[32];
    InfraredSignal* signal;
} ExpectedSignal;

static void
    verify_all_signals(const InfraredRemote* remote, const ExpectedSignal* expected, size_t count) {
    assert(g_storage->active_open_files == 0);
    assert(infrared_remote_get_signal_count(remote) == count);
    InfraredSignal* loaded = infrared_signal_alloc();
    for(size_t i = 0; i < count; i++) {
        assert(strcmp(infrared_remote_get_signal_name(remote, i), expected[i].name) == 0);
        size_t found_idx = 9999;
        assert(infrared_remote_get_signal_index(remote, expected[i].name, &found_idx));
        assert(found_idx == i);
        InfraredErrorCode err = infrared_remote_load_signal(remote, loaded, i);
        assert(err == InfraredErrorCodeNone);
        assert(g_storage->active_open_files == 0);
        assert_signals_equal(loaded, expected[i].signal);
    }
    infrared_signal_free(loaded);
}

static void build_50_signal_remote(
    const char* path,
    ExpectedSignal expected[BENCH_SIGNALS],
    size_t* out_file_size) {
    InfraredRemote* remote = infrared_remote_alloc();
    assert(infrared_remote_create(remote, path) == InfraredErrorCodeNone);
    for(size_t i = 0; i < BENCH_SIGNALS; i++) {
        snprintf(expected[i].name, sizeof(expected[i].name), "Btn_%02zu", i);
        expected[i].signal = infrared_signal_alloc();
        if(i % 2 == 0) {
            /* Large raw signal (~200 timings -> ~1.1 KB text) */
            make_raw_signal(expected[i].signal, (uint32_t)(i + 1), 360);
        } else {
            make_parsed_signal(expected[i].signal, (uint32_t)(0x10 + i), (uint32_t)(0x20 + i));
        }
        assert(
            infrared_remote_append_signal(remote, expected[i].signal, expected[i].name) ==
            InfraredErrorCodeNone);
    }
    infrared_remote_free(remote);

    FileInfo info = {0};
    assert(storage_common_stat(g_storage, path, &info) == FSE_OK);
    *out_file_size = (size_t)info.size;
}

static void free_expected_signals(ExpectedSignal* expected, size_t count) {
    for(size_t i = 0; i < count; i++) {
        infrared_signal_free(expected[i].signal);
    }
}

static void test_benchmark_and_o1_seek(bool bench_only) {
    const char* path = EXT_PATH("infrared/bench50.ir");
    ExpectedSignal expected[BENCH_SIGNALS];
    size_t file_size = 0;
    build_50_signal_remote(path, expected, &file_size);

    InfraredRemote* remote = infrared_remote_alloc();
    assert(infrared_remote_load(remote, path) == InfraredErrorCodeNone);
    assert(g_storage->active_open_files == 0);
    verify_all_signals(remote, expected, BENCH_SIGNALS);

    /* Measure load_signal at indices 0, 24, 49 */
    const size_t indices[3] = {0, 24, 49};
    InfraredSignal* sig = infrared_signal_alloc();
    printf("[bench] 50-signal mixed remote size = %zu bytes\n", file_size);
    for(size_t k = 0; k < 3; k++) {
        const size_t idx = indices[k];
        mock_storage_reset_counters(g_storage);
        uint64_t t0 = now_us();
        InfraredErrorCode err = infrared_remote_load_signal(remote, sig, idx);
        uint64_t elapsed = now_us() - t0;
        assert(err == InfraredErrorCodeNone);
        assert_signals_equal(sig, expected[idx].signal);
        printf(
            "[bench] load_signal(idx=%zu): bytes_read=%zu, open_calls=%zu, elapsed=%llu us\n",
            idx,
            g_storage->counters.bytes_read,
            g_storage->counters.open_calls,
            (unsigned long long)elapsed);
        if(!bench_only && idx == 49) {
            /* Regression assertion: index 49 must read far less than half the file size */
            assert(g_storage->counters.bytes_read < file_size / 2);
            assert(g_storage->counters.bytes_read <= 4096);
        }
    }

    /* Measure move_signal 49 -> 0 */
    mock_storage_reset_counters(g_storage);
    uint64_t t0 = now_us();
    assert(infrared_remote_move_signal(remote, 49, 0) == InfraredErrorCodeNone);
    uint64_t elapsed_49_0 = now_us() - t0;
    printf(
        "[bench] move_signal(49 -> 0): open_calls=%zu, swp_opens=%zu, rename_calls=%zu, bytes_read=%zu, bytes_written=%zu, elapsed=%llu us\n",
        g_storage->counters.open_calls,
        g_storage->counters.swp_opens,
        g_storage->counters.rename_calls,
        g_storage->counters.bytes_read,
        g_storage->counters.bytes_written,
        (unsigned long long)elapsed_49_0);
    if(!bench_only) {
        assert(g_storage->counters.open_calls == 3);
        assert(g_storage->counters.swp_opens == 1);
        assert(g_storage->counters.rename_calls == 1);
        assert(g_storage->counters.bytes_written == file_size);
    }

    /* Update expected model for 49 -> 0 */
    ExpectedSignal moved = expected[49];
    memmove(&expected[1], &expected[0], sizeof(ExpectedSignal) * 49);
    expected[0] = moved;
    verify_all_signals(remote, expected, BENCH_SIGNALS);

    /* Measure move_signal 0 -> 49 */
    mock_storage_reset_counters(g_storage);
    t0 = now_us();
    assert(infrared_remote_move_signal(remote, 0, 49) == InfraredErrorCodeNone);
    uint64_t elapsed_0_49 = now_us() - t0;
    printf(
        "[bench] move_signal(0 -> 49): open_calls=%zu, swp_opens=%zu, rename_calls=%zu, bytes_read=%zu, bytes_written=%zu, elapsed=%llu us\n",
        g_storage->counters.open_calls,
        g_storage->counters.swp_opens,
        g_storage->counters.rename_calls,
        g_storage->counters.bytes_read,
        g_storage->counters.bytes_written,
        (unsigned long long)elapsed_0_49);
    if(!bench_only) {
        assert(g_storage->counters.open_calls == 3);
        assert(g_storage->counters.swp_opens == 1);
        assert(g_storage->counters.rename_calls == 1);
        assert(g_storage->counters.bytes_written == file_size);
    }

    /* Update expected model for 0 -> 49 */
    moved = expected[0];
    memmove(&expected[0], &expected[1], sizeof(ExpectedSignal) * 49);
    expected[49] = moved;
    verify_all_signals(remote, expected, BENCH_SIGNALS);

    /* Also confirm O(1) load on index 49 still holds AFTER move */
    mock_storage_reset_counters(g_storage);
    assert(infrared_remote_load_signal(remote, sig, 49) == InfraredErrorCodeNone);
    assert_signals_equal(sig, expected[49].signal);
    if(!bench_only) {
        assert(g_storage->counters.bytes_read < file_size / 2);
    }

    infrared_signal_free(sig);
    infrared_remote_free(remote);
    free_expected_signals(expected, BENCH_SIGNALS);
    storage_common_remove(g_storage, path);
}

static void test_mutations_and_moves(void) {
    const char* path = EXT_PATH("infrared/mut.ir");
    InfraredRemote* remote = infrared_remote_alloc();
    assert(infrared_remote_create(remote, path) == InfraredErrorCodeNone);

    ExpectedSignal exp[10];
    size_t count = 0;

    /* Append 4 mixed signals */
    for(size_t i = 0; i < 4; i++) {
        snprintf(exp[count].name, sizeof(exp[count].name), "S%zu", i);
        exp[count].signal = infrared_signal_alloc();
        if(i % 2 == 0) {
            make_parsed_signal(exp[count].signal, (uint32_t)(i + 1), (uint32_t)(i + 10));
        } else {
            make_raw_signal(exp[count].signal, (uint32_t)(i + 5), 24 + i * 4);
        }
        assert(
            infrared_remote_append_signal(remote, exp[count].signal, exp[count].name) ==
            InfraredErrorCodeNone);
        count++;
        verify_all_signals(remote, exp, count);
    }

    /* Insert at front (index 0) */
    memmove(&exp[1], &exp[0], sizeof(ExpectedSignal) * count);
    strcpy(exp[0].name, "Front");
    exp[0].signal = infrared_signal_alloc();
    make_raw_signal(exp[0].signal, 99, 40);
    assert(
        infrared_remote_insert_signal(remote, exp[0].signal, exp[0].name, 0) ==
        InfraredErrorCodeNone);
    count++;
    verify_all_signals(remote, exp, count);

    /* Insert in middle (index 2) */
    memmove(&exp[3], &exp[2], sizeof(ExpectedSignal) * (count - 2));
    strcpy(exp[2].name, "Middle");
    exp[2].signal = infrared_signal_alloc();
    make_parsed_signal(exp[2].signal, 0x42, 0x99);
    assert(
        infrared_remote_insert_signal(remote, exp[2].signal, exp[2].name, 2) ==
        InfraredErrorCodeNone);
    count++;
    verify_all_signals(remote, exp, count);

    /* Insert at >= count (delegates to append) */
    strcpy(exp[count].name, "Tail");
    exp[count].signal = infrared_signal_alloc();
    make_parsed_signal(exp[count].signal, 0x77, 0x88);
    assert(
        infrared_remote_insert_signal(remote, exp[count].signal, exp[count].name, count + 5) ==
        InfraredErrorCodeNone);
    count++;
    verify_all_signals(remote, exp, count);

    /* Rename signal at index 1 to a much longer name (shifts all later offsets) */
    strcpy(exp[1].name, "VeryLongRenamedSignalName");
    assert(infrared_remote_rename_signal(remote, 1, exp[1].name) == InfraredErrorCodeNone);
    verify_all_signals(remote, exp, count);

    /* Rename signal at index 1 to a shorter name */
    strcpy(exp[1].name, "A");
    assert(infrared_remote_rename_signal(remote, 1, exp[1].name) == InfraredErrorCodeNone);
    verify_all_signals(remote, exp, count);

    /* Move no-op */
    assert(infrared_remote_move_signal(remote, 2, 2) == InfraredErrorCodeNone);
    verify_all_signals(remote, exp, count);

    /* Move forward (1 -> 4) */
    assert(infrared_remote_move_signal(remote, 1, 4) == InfraredErrorCodeNone);
    {
        ExpectedSignal tmp = exp[1];
        memmove(&exp[1], &exp[2], sizeof(ExpectedSignal) * 3);
        exp[4] = tmp;
    }
    verify_all_signals(remote, exp, count);

    /* Move backward (5 -> 1) */
    assert(infrared_remote_move_signal(remote, 5, 1) == InfraredErrorCodeNone);
    {
        ExpectedSignal tmp = exp[5];
        memmove(&exp[2], &exp[1], sizeof(ExpectedSignal) * 4);
        exp[1] = tmp;
    }
    verify_all_signals(remote, exp, count);

    /* Move to last index (2 -> count - 1) */
    assert(infrared_remote_move_signal(remote, 2, count - 1) == InfraredErrorCodeNone);
    {
        ExpectedSignal tmp = exp[2];
        memmove(&exp[2], &exp[3], sizeof(ExpectedSignal) * (count - 3));
        exp[count - 1] = tmp;
    }
    verify_all_signals(remote, exp, count);

    /* Move from last index to 0 */
    assert(infrared_remote_move_signal(remote, count - 1, 0) == InfraredErrorCodeNone);
    {
        ExpectedSignal tmp = exp[count - 1];
        memmove(&exp[1], &exp[0], sizeof(ExpectedSignal) * (count - 1));
        exp[0] = tmp;
    }
    verify_all_signals(remote, exp, count);

    /* Adjacent moves */
    assert(infrared_remote_move_signal(remote, 2, 3) == InfraredErrorCodeNone);
    {
        ExpectedSignal tmp = exp[2];
        exp[2] = exp[3];
        exp[3] = tmp;
    }
    verify_all_signals(remote, exp, count);

    assert(infrared_remote_move_signal(remote, 3, 2) == InfraredErrorCodeNone);
    {
        ExpectedSignal tmp = exp[3];
        exp[3] = exp[2];
        exp[2] = tmp;
    }
    verify_all_signals(remote, exp, count);

    /* Delete middle, front, last */
    assert(infrared_remote_delete_signal(remote, 3) == InfraredErrorCodeNone);
    infrared_signal_free(exp[3].signal);
    memmove(&exp[3], &exp[4], sizeof(ExpectedSignal) * (count - 4));
    count--;
    verify_all_signals(remote, exp, count);

    assert(infrared_remote_delete_signal(remote, 0) == InfraredErrorCodeNone);
    infrared_signal_free(exp[0].signal);
    memmove(&exp[0], &exp[1], sizeof(ExpectedSignal) * (count - 1));
    count--;
    verify_all_signals(remote, exp, count);

    assert(infrared_remote_delete_signal(remote, count - 1) == InfraredErrorCodeNone);
    infrared_signal_free(exp[count - 1].signal);
    count--;
    verify_all_signals(remote, exp, count);

    /* Rename file and verify all signals still load */
    const char* new_path = EXT_PATH("infrared/mut_renamed.ir");
    assert(infrared_remote_rename(remote, new_path) == InfraredErrorCodeNone);
    verify_all_signals(remote, exp, count);

    /* Remove remote and verify reset */
    assert(infrared_remote_remove(remote) == InfraredErrorCodeNone);
    assert(infrared_remote_get_signal_count(remote) == 0);

    free_expected_signals(exp, count);
    infrared_remote_free(remote);
}

static void test_error_index_and_rollback(void) {
    /* 1. Error index on corrupt signal body in infrared_remote_load_signal */
    const char* corrupt_path = EXT_PATH("infrared/corrupt.ir");
    mock_storage_seed(
        g_storage,
        corrupt_path,
        "Filetype: IR signals file\n"
        "Version: 1\n"
        "# \n"
        "name: Good0\n"
        "type: parsed\n"
        "protocol: NEC\n"
        "address: 04 00 00 00\n"
        "command: 08 00 00 00\n"
        "# \n"
        "name: Bad1\n"
        "type: bogus\n"
        "# \n"
        "name: Good2\n"
        "type: parsed\n"
        "protocol: NEC\n"
        "address: 05 00 00 00\n"
        "command: 09 00 00 00\n");

    InfraredRemote* remote = infrared_remote_alloc();
    assert(infrared_remote_load(remote, corrupt_path) == InfraredErrorCodeNone);
    assert(infrared_remote_get_signal_count(remote) == 3);

    InfraredSignal* sig = infrared_signal_alloc();
    assert(infrared_remote_load_signal(remote, sig, 0) == InfraredErrorCodeNone);
    InfraredErrorCode err = infrared_remote_load_signal(remote, sig, 1);
    assert(INFRARED_ERROR_GET_CODE(err) == InfraredErrorCodeSignalTypeUnknown);
    assert(INFRARED_ERROR_GET_INDEX(err) == 1);
    assert(infrared_remote_load_signal(remote, sig, 2) == InfraredErrorCodeNone);

    infrared_remote_free(remote);
    storage_common_remove(g_storage, corrupt_path);

    /* 2. Rollback safety on write failure, read failure, and rename failure */
    const char* rb_path = EXT_PATH("infrared/rollback.ir");
    remote = infrared_remote_alloc();
    assert(infrared_remote_create(remote, rb_path) == InfraredErrorCodeNone);

    ExpectedSignal exp[5];
    for(size_t i = 0; i < 5; i++) {
        snprintf(exp[i].name, sizeof(exp[i].name), "Btn%zu", i);
        exp[i].signal = infrared_signal_alloc();
        make_raw_signal(exp[i].signal, (uint32_t)(i + 10), 120);
        assert(
            infrared_remote_append_signal(remote, exp[i].signal, exp[i].name) ==
            InfraredErrorCodeNone);
    }
    verify_all_signals(remote, exp, 5);

    /* Inject write failure mid-batch during move_signal */
    g_storage->fail_write_after = 2;
    err = infrared_remote_move_signal(remote, 4, 0);
    mock_storage_clear_faults(g_storage);
    assert(INFRARED_ERROR_PRESENT(err));
    assert(mock_storage_count_swp_files(g_storage) == 0);
    assert(g_storage->active_open_files == 0);
    verify_all_signals(remote, exp, 5);

    /* Inject read failure mid-batch during delete_signal */
    g_storage->fail_read_after = 2;
    err = infrared_remote_delete_signal(remote, 1);
    mock_storage_clear_faults(g_storage);
    assert(INFRARED_ERROR_PRESENT(err));
    assert(mock_storage_count_swp_files(g_storage) == 0);
    assert(g_storage->active_open_files == 0);
    verify_all_signals(remote, exp, 5);

    /* Inject rename failure at end of batch during rename_signal */
    g_storage->fail_next_rename = true;
    err = infrared_remote_rename_signal(remote, 2, "RenamedFail");
    mock_storage_clear_faults(g_storage);
    assert(INFRARED_ERROR_PRESENT(err));
    assert(mock_storage_count_swp_files(g_storage) == 0);
    assert(g_storage->active_open_files == 0);
    verify_all_signals(remote, exp, 5);

    infrared_signal_free(sig);
    infrared_remote_free(remote);
    free_expected_signals(exp, 5);
    storage_common_remove(g_storage, rb_path);
}

int main(int argc, char** argv) {
    bool bench_only = (argc > 1 && strcmp(argv[1], "--bench-only") == 0);
    g_storage = mock_storage_alloc();

    test_benchmark_and_o1_seek(bench_only);
    if(!bench_only) {
        test_mutations_and_moves();
        test_error_index_and_rollback();
    }

    mock_storage_free(g_storage);
    g_storage = NULL;
    printf("infrared_remote host tests passed!\n");
    return 0;
}
