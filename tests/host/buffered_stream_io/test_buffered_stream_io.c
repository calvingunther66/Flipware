#include <furi.h>
#include <core/memmgr_heap.h>
#include <storage/storage.h>
#include <flipper_format/flipper_format.h>
#include <flipper_format/flipper_format_i.h>
#include <flipper_format/flipper_format_stream.h>
#include <toolbox/stream/stream.h>
#include <toolbox/stream/file_stream.h>
#include <toolbox/stream/buffered_file_stream.h>

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_FILES 16
#define MAX_PATH  128

typedef struct {
    bool used;
    char path[MAX_PATH];
    uint8_t* data;
    size_t size;
    size_t cap;
} MemFile;

typedef struct {
    size_t write_calls;
    size_t read_calls;
    size_t seek_calls;
    size_t tell_calls;
    size_t size_calls;
} StorageCounters;

struct Storage {
    MemFile files[MAX_FILES];
    StorageCounters counters;
    bool fail_next_write;
};

struct File {
    Storage* storage;
    MemFile* mem;
    size_t pos;
    bool open;
    FS_Error error;
};

size_t memmgr_heap_get_max_free_block(void) {
    return 65536;
}

static Storage* mock_storage_alloc(void) {
    return calloc(1, sizeof(Storage));
}

static void mock_storage_free(Storage* storage) {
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

static void mock_storage_seed(Storage* storage, const char* path, const char* content) {
    MemFile* f = mock_storage_find(storage, path);
    if(!f) f = mock_storage_create(storage, path);
    assert(f != NULL);
    size_t len = strlen(content);
    free(f->data);
    f->data = len ? malloc(len) : NULL;
    if(len) memcpy(f->data, content, len);
    f->size = len;
    f->cap = len;
}

static const uint8_t* mock_storage_get_bytes(Storage* storage, const char* path, size_t* out_len) {
    MemFile* f = mock_storage_find(storage, path);
    assert(f != NULL);
    *out_len = f->size;
    return f->data;
}

/* Mock storage_file_* implementation */

File* storage_file_alloc(Storage* storage) {
    File* file = calloc(1, sizeof(File));
    file->storage = storage;
    return file;
}

void storage_file_free(File* file) {
    free(file);
}

bool storage_file_open(
    File* file,
    const char* path,
    FS_AccessMode access_mode,
    FS_OpenMode open_mode) {
    (void)access_mode;
    if(strstr(path, "nonexistent_dir") != NULL) {
        file->error = FSE_NOT_EXIST;
        file->open = false;
        return false;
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
        f->size = 0;
        file->pos = 0;
    } else if(open_mode == FSOM_OPEN_APPEND) {
        if(!f) f = mock_storage_create(file->storage, path);
        file->pos = f->size;
    } else if(open_mode == FSOM_CREATE_NEW) {
        if(f) {
            file->error = FSE_EXIST;
            return false;
        }
        f = mock_storage_create(file->storage, path);
        file->pos = 0;
    } else {
        if(!f) f = mock_storage_create(file->storage, path);
        file->pos = 0;
    }

    file->mem = f;
    file->open = true;
    file->error = FSE_OK;
    return true;
}

bool storage_file_close(File* file) {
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
    file->storage->counters.tell_calls++;
    if(!file->open || !file->mem) return 0;
    return file->pos;
}

uint64_t storage_file_size(File* file) {
    file->storage->counters.size_calls++;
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
    size_t avail = (file->pos < file->mem->size) ? (file->mem->size - file->pos) : 0;
    size_t n = bytes_to_read < avail ? bytes_to_read : avail;
    if(n > 0) {
        memcpy(buff, file->mem->data + file->pos, n);
        file->pos += n;
    }
    return n;
}

size_t storage_file_write(File* file, const void* buff, size_t bytes_to_write) {
    file->storage->counters.write_calls++;
    if(!file->open || !file->mem) return 0;
    if(file->storage->fail_next_write) {
        file->storage->fail_next_write = false;
        file->error = FSE_INTERNAL;
        return 0;
    }
    size_t needed = file->pos + bytes_to_write;
    if(needed > file->mem->cap) {
        size_t new_cap = file->mem->cap ? file->mem->cap * 2 : 256;
        while(new_cap < needed)
            new_cap *= 2;
        file->mem->data = realloc(file->mem->data, new_cap);
        file->mem->cap = new_cap;
    }
    if(bytes_to_write > 0) {
        memcpy(file->mem->data + file->pos, buff, bytes_to_write);
        file->pos += bytes_to_write;
        if(file->pos > file->mem->size) file->mem->size = file->pos;
    }
    return bytes_to_write;
}

FS_Error storage_common_remove(Storage* storage, const char* path) {
    MemFile* f = mock_storage_find(storage, path);
    if(!f) return FSE_NOT_EXIST;
    free(f->data);
    memset(f, 0, sizeof(*f));
    return FSE_OK;
}

FS_Error storage_common_rename(Storage* storage, const char* old_path, const char* new_path) {
    MemFile* f = mock_storage_find(storage, old_path);
    if(!f) return FSE_NOT_EXIST;
    storage_common_remove(storage, new_path);
    strncpy(f->path, new_path, MAX_PATH - 1);
    f->path[MAX_PATH - 1] = '\0';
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
    (void)fileextension;
    (void)max_len;
    furi_string_set_str((FuriString*)nextfilename, filename);
    return true;
}

/* Tests */

static void assert_file_equals(Storage* storage, const char* path, const char* expected) {
    size_t len = 0;
    const uint8_t* data = mock_storage_get_bytes(storage, path, &len);
    size_t exp_len = strlen(expected);
    if(len != exp_len || memcmp(data, expected, exp_len) != 0) {
        fprintf(
            stderr,
            "FAIL %s: expected (%zu bytes) \"%s\", got (%zu bytes) \"%.*s\"\n",
            path,
            exp_len,
            expected,
            len,
            (int)len,
            data ? (const char*)data : "");
        abort();
    }
}

static void test_buffered_append_cases(void) {
    Storage* storage = mock_storage_alloc();

    /* 1. Empty file */
    mock_storage_seed(storage, "/empty.ir", "");
    FlipperFormat* ff = flipper_format_buffered_file_alloc(storage);
    assert(flipper_format_buffered_file_open_append(ff, "/empty.ir"));
    assert(flipper_format_write_string_cstr(ff, "name", "Power"));
    assert(flipper_format_buffered_file_close(ff));
    flipper_format_free(ff);
    assert_file_equals(storage, "/empty.ir", "name: Power\n");

    /* 2. File with trailing LF */
    mock_storage_seed(storage, "/with_lf.ir", "Filetype: IR signals file\nVersion: 1\n");
    ff = flipper_format_buffered_file_alloc(storage);
    assert(flipper_format_buffered_file_open_append(ff, "/with_lf.ir"));
    assert(flipper_format_write_string_cstr(ff, "name", "Power"));
    assert(flipper_format_buffered_file_close(ff));
    flipper_format_free(ff);
    assert_file_equals(
        storage, "/with_lf.ir", "Filetype: IR signals file\nVersion: 1\nname: Power\n");

    /* 3. File without trailing LF */
    mock_storage_seed(storage, "/no_lf.ir", "Filetype: IR signals file\nVersion: 1");
    ff = flipper_format_buffered_file_alloc(storage);
    assert(flipper_format_buffered_file_open_append(ff, "/no_lf.ir"));
    assert(flipper_format_write_string_cstr(ff, "name", "Power"));
    assert(flipper_format_buffered_file_close(ff));
    flipper_format_free(ff);
    assert_file_equals(
        storage, "/no_lf.ir", "Filetype: IR signals file\nVersion: 1\nname: Power\n");

    /* 4. Open failure returns false immediately */
    ff = flipper_format_buffered_file_alloc(storage);
    assert(!flipper_format_buffered_file_open_append(ff, "/nonexistent_dir/file.ir"));
    flipper_format_free(ff);

    /* 5. Close flush failure propagates false */
    mock_storage_seed(storage, "/flush_fail.ir", "Filetype: IR signals file\n");
    ff = flipper_format_buffered_file_alloc(storage);
    assert(flipper_format_buffered_file_open_append(ff, "/flush_fail.ir"));
    assert(flipper_format_write_string_cstr(ff, "name", "Power"));
    storage->fail_next_write = true;
    assert(!flipper_format_buffered_file_close(ff));
    flipper_format_free(ff);

    mock_storage_free(storage);
    printf("PASS test_buffered_append_cases\n");
}

static void test_subghz_raw_write_and_playback_ipc(void) {
    Storage* storage = mock_storage_alloc();

    int32_t samples[512];
    for(size_t i = 0; i < 512; i++) {
        samples[i] = (i % 2 == 0) ? (int32_t)(300 + (i % 7) * 50) : -(int32_t)(250 + (i % 5) * 40);
    }

    /* flipper_format_file_alloc (now buffered) write */
    FlipperFormat* ff_file = flipper_format_file_alloc(storage);
    assert(flipper_format_file_open_always(ff_file, "/raw_file.sub"));
    assert(flipper_format_write_header_cstr(ff_file, "Flipper SubGhz RAW File", 1));
    assert(flipper_format_write_string_cstr(ff_file, "Protocol", "RAW"));
    assert(buffered_file_stream_sync(flipper_format_get_raw_stream(ff_file)));
    mock_storage_reset_counters(storage);
    assert(flipper_format_write_int32(ff_file, "RAW_Data", samples, 512));
    assert(flipper_format_file_close(ff_file));
    StorageCounters file_write = storage->counters;
    flipper_format_free(ff_file);

    /* Explicit flipper_format_buffered_file_alloc write */
    FlipperFormat* ff_buf = flipper_format_buffered_file_alloc(storage);
    assert(flipper_format_buffered_file_open_always(ff_buf, "/raw_buf.sub"));
    assert(flipper_format_write_header_cstr(ff_buf, "Flipper SubGhz RAW File", 1));
    assert(flipper_format_write_string_cstr(ff_buf, "Protocol", "RAW"));
    assert(buffered_file_stream_sync(flipper_format_get_raw_stream(ff_buf)));
    mock_storage_reset_counters(storage);
    assert(flipper_format_write_int32(ff_buf, "RAW_Data", samples, 512));
    assert(flipper_format_buffered_file_close(ff_buf));
    StorageCounters buf_write = storage->counters;
    flipper_format_free(ff_buf);

    /* Verify byte-identical output */
    size_t file_len = 0, buf_len = 0;
    const uint8_t* file_bytes = mock_storage_get_bytes(storage, "/raw_file.sub", &file_len);
    const uint8_t* buf_bytes = mock_storage_get_bytes(storage, "/raw_buf.sub", &buf_len);
    assert(file_len == buf_len);
    assert(memcmp(file_bytes, buf_bytes, file_len) == 0);

    printf(
        "Sub-GHz RAW 512-sample write: file_alloc=%zu writes, buffered_alloc=%zu writes (bytes=%zu)\n",
        file_write.write_calls,
        buf_write.write_calls,
        buf_len);
    assert(file_write.write_calls <= 4);
    assert(buf_write.write_calls <= 4);

    /* flipper_format_file_alloc (now buffered) playback */
    FuriString* line_file = furi_string_alloc();
    FuriString* proto = furi_string_alloc();
    ff_file = flipper_format_file_alloc(storage);
    assert(flipper_format_file_open_existing(ff_file, "/raw_buf.sub"));
    assert(flipper_format_read_string(ff_file, "Protocol", proto));
    Stream* s_file = flipper_format_get_raw_stream(ff_file);
    stream_seek(s_file, 1, StreamOffsetFromCurrent);
    mock_storage_reset_counters(storage);
    assert(stream_read_line(s_file, line_file));
    StorageCounters file_read = storage->counters;
    assert(flipper_format_file_close(ff_file));
    flipper_format_free(ff_file);

    /* Explicit flipper_format_buffered_file_alloc playback */
    FuriString* line_buf = furi_string_alloc();
    ff_buf = flipper_format_buffered_file_alloc(storage);
    assert(flipper_format_buffered_file_open_existing(ff_buf, "/raw_buf.sub"));
    assert(flipper_format_read_string(ff_buf, "Protocol", proto));
    Stream* s_buf = flipper_format_get_raw_stream(ff_buf);
    stream_seek(s_buf, 1, StreamOffsetFromCurrent);
    mock_storage_reset_counters(storage);
    assert(stream_read_line(s_buf, line_buf));
    StorageCounters buf_read = storage->counters;
    assert(flipper_format_buffered_file_close(ff_buf));
    flipper_format_free(ff_buf);

    assert(furi_string_equal(line_file, line_buf));
    printf(
        "Sub-GHz RAW 512-sample playback: file_alloc=(%zu reads, %zu seeks), buffered_alloc=(%zu reads, %zu seeks)\n",
        file_read.read_calls,
        file_read.seek_calls,
        buf_read.read_calls,
        buf_read.seek_calls);
    assert(file_read.read_calls <= 4);
    assert(file_read.seek_calls == 0);
    assert(buf_read.read_calls <= 4);
    assert(buf_read.seek_calls == 0);

    furi_string_free(line_file);
    furi_string_free(line_buf);
    furi_string_free(proto);
    mock_storage_free(storage);
    printf("PASS test_subghz_raw_write_and_playback_ipc\n");
}

static void test_infrared_raw_append_1024_ipc(void) {
    Storage* storage = mock_storage_alloc();

    uint32_t timings[1024];
    for(size_t i = 0; i < 1024; i++) {
        timings[i] = (uint32_t)(560 + (i % 4) * 560);
    }
    const uint32_t freq = 38000;
    const float duty_cycle = 0.33f;

    const char* header = "Filetype: IR signals file\nVersion: 1";
    mock_storage_seed(storage, "/ir_file.ir", header);
    mock_storage_seed(storage, "/ir_buf.ir", header);

    /* flipper_format_file_alloc (now buffered) append */
    mock_storage_reset_counters(storage);
    FlipperFormat* ff_file = flipper_format_file_alloc(storage);
    assert(flipper_format_file_open_append(ff_file, "/ir_file.ir"));
    assert(flipper_format_write_comment_cstr(ff_file, ""));
    assert(flipper_format_write_string_cstr(ff_file, "name", "RawBtn"));
    assert(flipper_format_write_string_cstr(ff_file, "type", "raw"));
    assert(flipper_format_write_uint32(ff_file, "frequency", &freq, 1));
    assert(flipper_format_write_float(ff_file, "duty_cycle", &duty_cycle, 1));
    assert(flipper_format_write_uint32(ff_file, "data", timings, 1024));
    assert(flipper_format_file_close(ff_file));
    StorageCounters file_ir = storage->counters;
    flipper_format_free(ff_file);

    /* Explicit flipper_format_buffered_file_alloc append */
    mock_storage_reset_counters(storage);
    FlipperFormat* ff_buf = flipper_format_buffered_file_alloc(storage);
    assert(flipper_format_buffered_file_open_append(ff_buf, "/ir_buf.ir"));
    assert(flipper_format_write_comment_cstr(ff_buf, ""));
    assert(flipper_format_write_string_cstr(ff_buf, "name", "RawBtn"));
    assert(flipper_format_write_string_cstr(ff_buf, "type", "raw"));
    assert(flipper_format_write_uint32(ff_buf, "frequency", &freq, 1));
    assert(flipper_format_write_float(ff_buf, "duty_cycle", &duty_cycle, 1));
    assert(flipper_format_write_uint32(ff_buf, "data", timings, 1024));
    assert(flipper_format_buffered_file_close(ff_buf));
    StorageCounters buf_ir = storage->counters;
    flipper_format_free(ff_buf);

    size_t file_len = 0, buf_len = 0;
    const uint8_t* file_bytes = mock_storage_get_bytes(storage, "/ir_file.ir", &file_len);
    const uint8_t* buf_bytes = mock_storage_get_bytes(storage, "/ir_buf.ir", &buf_len);
    assert(file_len == buf_len);
    assert(memcmp(file_bytes, buf_bytes, file_len) == 0);

    printf(
        "Infrared 1024-timing raw append: file_alloc=%zu writes, buffered_alloc=%zu writes (bytes=%zu)\n",
        file_ir.write_calls,
        buf_ir.write_calls,
        buf_len);
    assert(file_ir.write_calls <= 6);
    assert(buf_ir.write_calls <= 6);

    mock_storage_free(storage);
    printf("PASS test_infrared_raw_append_1024_ipc\n");
}

static void test_flipper_format_multikey_parse_ipc(void) {
    Storage* storage = mock_storage_alloc();

    /* Build a multi-key FlipperFormat file spanning multiple 1024-byte cache blocks */
    const size_t key_count = 48;
    FuriString* content = furi_string_alloc_set("Filetype: Flipper MultiKey Benchmark\n"
                                                "Version: 2\n"
                                                "# Benchmark payload with mixed key types\n");
    for(size_t i = 0; i < key_count; i++) {
        furi_string_cat_printf(
            content,
            "Str_%02zu: value_%02zu_payload\n"
            "Num_%02zu: %zu %zu\n"
            "Hex_%02zu: %02X %02X %02X %02X\n",
            i,
            i,
            i,
            i * 100 + 1,
            i * 100 + 2,
            i,
            (unsigned)(i & 0xFF),
            (unsigned)((i + 1) & 0xFF),
            (unsigned)((i + 2) & 0xFF),
            (unsigned)((i + 3) & 0xFF));
    }
    const size_t file_size = furi_string_size(content);
    assert(file_size > 2048);
    mock_storage_seed(storage, "/multikey.fff", furi_string_get_cstr(content));
    furi_string_free(content);

    FuriString* filetype = furi_string_alloc();
    FuriString* str_val = furi_string_alloc();
    uint32_t version = 0;
    uint32_t nums[2];
    uint8_t hex[4];
    char key_buf[32];
    char exp_buf[64];

    /* 1. Unbuffered FileStream baseline (pre-change behavior) */
    Stream* raw = file_stream_alloc(storage);
    assert(file_stream_open(raw, "/multikey.fff", FSAM_READ, FSOM_OPEN_EXISTING));
    mock_storage_reset_counters(storage);
    assert(flipper_format_stream_read_value_line(
        raw, "Filetype", FlipperStreamValueStr, filetype, 1, false));
    assert(flipper_format_stream_read_value_line(
        raw, "Version", FlipperStreamValueUint32, &version, 1, false));
    for(size_t i = 0; i < key_count; i++) {
        snprintf(key_buf, sizeof(key_buf), "Str_%02zu", i);
        assert(flipper_format_stream_read_value_line(
            raw, key_buf, FlipperStreamValueStr, str_val, 1, false));
        snprintf(key_buf, sizeof(key_buf), "Num_%02zu", i);
        assert(flipper_format_stream_read_value_line(
            raw, key_buf, FlipperStreamValueUint32, nums, 2, false));
        snprintf(key_buf, sizeof(key_buf), "Hex_%02zu", i);
        assert(flipper_format_stream_read_value_line(
            raw, key_buf, FlipperStreamValueHex, hex, 4, false));
    }
    StorageCounters unbuf = storage->counters;
    assert(file_stream_close(raw));
    stream_free(raw);

    /* 2. flipper_format_file_alloc (buffered) */
    FlipperFormat* ff = flipper_format_file_alloc(storage);
    assert(flipper_format_file_open_existing(ff, "/multikey.fff"));
    mock_storage_reset_counters(storage);
    assert(flipper_format_read_header(ff, filetype, &version));
    assert(furi_string_cmp_str(filetype, "Flipper MultiKey Benchmark") == 0);
    assert(version == 2);
    for(size_t i = 0; i < key_count; i++) {
        snprintf(key_buf, sizeof(key_buf), "Str_%02zu", i);
        snprintf(exp_buf, sizeof(exp_buf), "value_%02zu_payload", i);
        assert(flipper_format_read_string(ff, key_buf, str_val));
        assert(furi_string_cmp_str(str_val, exp_buf) == 0);

        snprintf(key_buf, sizeof(key_buf), "Num_%02zu", i);
        assert(flipper_format_read_uint32(ff, key_buf, nums, 2));
        assert(nums[0] == i * 100 + 1 && nums[1] == i * 100 + 2);

        snprintf(key_buf, sizeof(key_buf), "Hex_%02zu", i);
        assert(flipper_format_read_hex(ff, key_buf, hex, 4));
        assert(hex[0] == (uint8_t)(i & 0xFF));
        assert(hex[1] == (uint8_t)((i + 1) & 0xFF));
        assert(hex[2] == (uint8_t)((i + 2) & 0xFF));
        assert(hex[3] == (uint8_t)((i + 3) & 0xFF));
    }
    StorageCounters buf = storage->counters;
    assert(flipper_format_file_close(ff));
    flipper_format_free(ff);

    printf(
        "Multi-key parse (%zu bytes, %zu keys): unbuffered=(%zu reads, %zu seeks, %zu tells, %zu sizes), "
        "flipper_format_file_alloc=(%zu reads, %zu seeks, %zu tells, %zu sizes)\n",
        file_size,
        key_count * 3 + 2,
        unbuf.read_calls,
        unbuf.seek_calls,
        unbuf.tell_calls,
        unbuf.size_calls,
        buf.read_calls,
        buf.seek_calls,
        buf.tell_calls,
        buf.size_calls);
    fflush(stdout);

    /* Unbuffered baseline must show the multi-IPC-per-token pathology */
    assert(unbuf.seek_calls >= key_count * 3);
    assert(unbuf.read_calls >= key_count * 3);

    /* Buffered flipper_format_file_alloc must coalesce reads and keep in-cache seeks out of StorageSrv */
    assert(buf.read_calls * 10 < unbuf.read_calls);
    assert(buf.seek_calls * 20 < unbuf.seek_calls);

    /* 3. Single-cache-block (< 1024 B) multi-key parse must have 0 seeks and 1 read IPC */
    FuriString* small = furi_string_alloc_set("Filetype: Small\nVersion: 1\n");
    for(size_t i = 0; i < 16; i++) {
        furi_string_cat_printf(small, "Key_%02zu: val_%02zu\n", i, i);
    }
    furi_string_cat_str(small, "# trailing comment past 32-byte parser read chunk\n");
    assert(furi_string_size(small) < 1024);
    mock_storage_seed(storage, "/small.fff", furi_string_get_cstr(small));
    furi_string_free(small);

    ff = flipper_format_file_alloc(storage);
    assert(flipper_format_file_open_existing(ff, "/small.fff"));
    mock_storage_reset_counters(storage);
    assert(flipper_format_read_header(ff, filetype, &version));
    for(size_t i = 0; i < 16; i++) {
        snprintf(key_buf, sizeof(key_buf), "Key_%02zu", i);
        snprintf(exp_buf, sizeof(exp_buf), "val_%02zu", i);
        assert(flipper_format_read_string(ff, key_buf, str_val));
        assert(furi_string_cmp_str(str_val, exp_buf) == 0);
    }
    StorageCounters small_buf = storage->counters;
    assert(flipper_format_file_close(ff));
    flipper_format_free(ff);
    printf(
        "Single-block multi-key parse (18 keys): flipper_format_file_alloc=(%zu reads, %zu seeks)\n",
        small_buf.read_calls,
        small_buf.seek_calls);
    fflush(stdout);
    assert(small_buf.read_calls == 1);
    assert(small_buf.seek_calls == 0);

    furi_string_free(filetype);
    furi_string_free(str_val);
    mock_storage_free(storage);
    printf("PASS test_flipper_format_multikey_parse_ipc\n");
}

static void test_buffered_file_stream_open_reuses_clean_cache(void) {
    Storage* storage = mock_storage_alloc();
    mock_storage_seed(storage, "/file_a.txt", "AAAAAAAAAA_STALE_READ_DATA_FROM_A");
    mock_storage_seed(storage, "/file_b.txt", "BBBBBBBBBB_FRESH_DATA_FROM_B");

    /* 1. Reopen after partial read without closing must drop stale read cache */
    Stream* stream = buffered_file_stream_alloc(storage);
    assert(buffered_file_stream_open(stream, "/file_a.txt", FSAM_READ, FSOM_OPEN_EXISTING));
    uint8_t buf[32] = {0};
    assert(stream_read(stream, buf, 5) == 5);
    assert(memcmp(buf, "AAAAA", 5) == 0);

    assert(buffered_file_stream_open(stream, "/file_b.txt", FSAM_READ, FSOM_OPEN_EXISTING));
    memset(buf, 0, sizeof(buf));
    assert(stream_read(stream, buf, 10) == 10);
    assert(memcmp(buf, "BBBBBBBBBB", 10) == 0);
    assert(buffered_file_stream_close(stream));
    stream_free(stream);

    /* 2. Reopen after dirty write without closing must reset sync_pending */
    mock_storage_seed(storage, "/write_a.txt", "");
    mock_storage_seed(storage, "/target_b.txt", "UNCHANGED_B");
    stream = buffered_file_stream_alloc(storage);
    assert(buffered_file_stream_open(stream, "/write_a.txt", FSAM_READ_WRITE, FSOM_CREATE_ALWAYS));
    assert(stream_write_cstring(stream, "DIRTY_A") == 7);
    assert(
        buffered_file_stream_open(stream, "/target_b.txt", FSAM_READ_WRITE, FSOM_OPEN_EXISTING));
    assert(buffered_file_stream_close(stream));
    stream_free(stream);
    assert_file_equals(storage, "/target_b.txt", "UNCHANGED_B");

    /* 3. FlipperFormat handle reuse via flipper_format_file_open_existing */
    mock_storage_seed(storage, "/ff_a.fff", "Filetype: A\nVersion: 1\nKey: FromA\n");
    mock_storage_seed(storage, "/ff_b.fff", "Filetype: B\nVersion: 2\nKey: FromB\n");
    FlipperFormat* ff = flipper_format_file_alloc(storage);
    FuriString* val = furi_string_alloc();
    uint32_t ver = 0;

    assert(flipper_format_file_open_existing(ff, "/ff_a.fff"));
    assert(flipper_format_read_header(ff, val, &ver));
    assert(furi_string_cmp_str(val, "A") == 0 && ver == 1);

    /* Reopen without closing A */
    assert(flipper_format_file_open_existing(ff, "/ff_b.fff"));
    assert(flipper_format_read_header(ff, val, &ver));
    assert(furi_string_cmp_str(val, "B") == 0 && ver == 2);
    assert(flipper_format_read_string(ff, "Key", val));
    assert(furi_string_cmp_str(val, "FromB") == 0);
    assert(flipper_format_file_close(ff));

    flipper_format_free(ff);
    furi_string_free(val);
    mock_storage_free(storage);
    printf("PASS test_buffered_file_stream_open_reuses_clean_cache\n");
}

static void test_flipper_format_file_crud_and_cursor(void) {
    Storage* storage = mock_storage_alloc();
    const char* path = "/crud.fff";

    /* open_new succeeds on fresh path, writes flush on free without explicit close */
    FlipperFormat* ff = flipper_format_file_alloc(storage);
    assert(flipper_format_file_open_new(ff, path));
    assert(flipper_format_write_header_cstr(ff, "CRUD Test", 1));
    assert(flipper_format_write_string_cstr(ff, "Alpha", "one"));
    const uint32_t init_u32 = 42;
    assert(flipper_format_write_uint32(ff, "Beta", &init_u32, 1));
    assert(flipper_format_write_string_cstr(ff, "Gamma", "three"));
    flipper_format_free(ff);

    /* open_new fails on existing path */
    ff = flipper_format_file_alloc(storage);
    assert(!flipper_format_file_open_new(ff, path));
    flipper_format_free(ff);

    /* update, delete, seek, tell, rewind */
    ff = flipper_format_file_alloc(storage);
    assert(flipper_format_file_open_existing(ff, path));
    assert(flipper_format_tell(ff) == 0);
    assert(flipper_format_update_string_cstr(ff, "Alpha", "ONE_UPDATED"));
    assert(flipper_format_rewind(ff));
    assert(flipper_format_tell(ff) == 0);
    assert(flipper_format_delete_key(ff, "Beta"));
    assert(flipper_format_file_close(ff));
    flipper_format_free(ff);

    /* verify final contents */
    ff = flipper_format_file_alloc(storage);
    FuriString* s = furi_string_alloc();
    uint32_t ver = 0;
    assert(flipper_format_file_open_existing(ff, path));
    assert(flipper_format_read_header(ff, s, &ver));
    assert(furi_string_cmp_str(s, "CRUD Test") == 0 && ver == 1);
    size_t after_header = flipper_format_tell(ff);
    assert(after_header > 0);
    assert(flipper_format_read_string(ff, "Alpha", s));
    assert(furi_string_cmp_str(s, "ONE_UPDATED") == 0);
    assert(!flipper_format_key_exist(ff, "Beta"));
    assert(flipper_format_read_string(ff, "Gamma", s));
    assert(furi_string_cmp_str(s, "three") == 0);
    assert(flipper_format_seek(ff, (int32_t)after_header, FlipperFormatOffsetFromStart));
    assert(flipper_format_tell(ff) == after_header);
    assert(flipper_format_read_string(ff, "Alpha", s));
    assert(furi_string_cmp_str(s, "ONE_UPDATED") == 0);
    assert(flipper_format_file_close(ff));
    flipper_format_free(ff);

    furi_string_free(s);
    mock_storage_free(storage);
    printf("PASS test_flipper_format_file_crud_and_cursor\n");
}

int main(void) {
    test_buffered_append_cases();
    test_subghz_raw_write_and_playback_ipc();
    test_infrared_raw_append_1024_ipc();
    test_flipper_format_multikey_parse_ipc();
    test_buffered_file_stream_open_reuses_clean_cache();
    test_flipper_format_file_crud_and_cursor();
    return 0;
}
