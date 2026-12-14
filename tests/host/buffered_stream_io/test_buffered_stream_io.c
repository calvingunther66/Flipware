#include <furi.h>
#include <core/memmgr_heap.h>
#include <storage/storage.h>
#include <flipper_format/flipper_format.h>
#include <flipper_format/flipper_format_i.h>
#include <toolbox/stream/stream.h>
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
    (void)filename;
    (void)fileextension;
    (void)nextfilename;
    (void)max_len;
    return false;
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

    /* Unbuffered write */
    FlipperFormat* ff_unbuf = flipper_format_file_alloc(storage);
    assert(flipper_format_file_open_always(ff_unbuf, "/raw_unbuf.sub"));
    assert(flipper_format_write_header_cstr(ff_unbuf, "Flipper SubGhz RAW File", 1));
    assert(flipper_format_write_string_cstr(ff_unbuf, "Protocol", "RAW"));
    mock_storage_reset_counters(storage);
    assert(flipper_format_write_int32(ff_unbuf, "RAW_Data", samples, 512));
    assert(flipper_format_file_close(ff_unbuf));
    StorageCounters unbuf_write = storage->counters;
    flipper_format_free(ff_unbuf);

    /* Buffered write */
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
    size_t unbuf_len = 0, buf_len = 0;
    const uint8_t* unbuf_bytes = mock_storage_get_bytes(storage, "/raw_unbuf.sub", &unbuf_len);
    const uint8_t* buf_bytes = mock_storage_get_bytes(storage, "/raw_buf.sub", &buf_len);
    assert(unbuf_len == buf_len);
    assert(memcmp(unbuf_bytes, buf_bytes, unbuf_len) == 0);

    printf(
        "Sub-GHz RAW 512-sample write: unbuffered=%zu writes, buffered=%zu writes (bytes=%zu)\n",
        unbuf_write.write_calls,
        buf_write.write_calls,
        buf_len);
    assert(unbuf_write.write_calls > 500);
    assert(buf_write.write_calls <= 4);

    /* Unbuffered playback (matching subghz_file_encoder_worker_thread) */
    FuriString* line_unbuf = furi_string_alloc();
    FuriString* proto = furi_string_alloc();
    ff_unbuf = flipper_format_file_alloc(storage);
    assert(flipper_format_file_open_existing(ff_unbuf, "/raw_buf.sub"));
    assert(flipper_format_read_string(ff_unbuf, "Protocol", proto));
    Stream* s_unbuf = flipper_format_get_raw_stream(ff_unbuf);
    stream_seek(s_unbuf, 1, StreamOffsetFromCurrent);
    mock_storage_reset_counters(storage);
    assert(stream_read_line(s_unbuf, line_unbuf));
    StorageCounters unbuf_read = storage->counters;
    assert(flipper_format_file_close(ff_unbuf));
    flipper_format_free(ff_unbuf);

    /* Buffered playback */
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

    assert(furi_string_equal(line_unbuf, line_buf));
    printf(
        "Sub-GHz RAW 512-sample playback: unbuffered=(%zu reads, %zu seeks), buffered=(%zu reads, %zu seeks)\n",
        unbuf_read.read_calls,
        unbuf_read.seek_calls,
        buf_read.read_calls,
        buf_read.seek_calls);
    assert(unbuf_read.read_calls >= 70);
    assert(unbuf_read.seek_calls >= 1);
    assert(buf_read.read_calls <= 4);
    assert(buf_read.seek_calls == 0);

    furi_string_free(line_unbuf);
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
    mock_storage_seed(storage, "/ir_unbuf.ir", header);
    mock_storage_seed(storage, "/ir_buf.ir", header);

    /* Unbuffered append */
    mock_storage_reset_counters(storage);
    FlipperFormat* ff_unbuf = flipper_format_file_alloc(storage);
    assert(flipper_format_file_open_append(ff_unbuf, "/ir_unbuf.ir"));
    assert(flipper_format_write_comment_cstr(ff_unbuf, ""));
    assert(flipper_format_write_string_cstr(ff_unbuf, "name", "RawBtn"));
    assert(flipper_format_write_string_cstr(ff_unbuf, "type", "raw"));
    assert(flipper_format_write_uint32(ff_unbuf, "frequency", &freq, 1));
    assert(flipper_format_write_float(ff_unbuf, "duty_cycle", &duty_cycle, 1));
    assert(flipper_format_write_uint32(ff_unbuf, "data", timings, 1024));
    assert(flipper_format_file_close(ff_unbuf));
    StorageCounters unbuf_ir = storage->counters;
    flipper_format_free(ff_unbuf);

    /* Buffered append */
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

    size_t unbuf_len = 0, buf_len = 0;
    const uint8_t* unbuf_bytes = mock_storage_get_bytes(storage, "/ir_unbuf.ir", &unbuf_len);
    const uint8_t* buf_bytes = mock_storage_get_bytes(storage, "/ir_buf.ir", &buf_len);
    assert(unbuf_len == buf_len);
    assert(memcmp(unbuf_bytes, buf_bytes, unbuf_len) == 0);

    printf(
        "Infrared 1024-timing raw append: unbuffered=%zu writes, buffered=%zu writes (bytes=%zu)\n",
        unbuf_ir.write_calls,
        buf_ir.write_calls,
        buf_len);
    assert(unbuf_ir.write_calls > 1000);
    assert(buf_ir.write_calls <= 6);

    mock_storage_free(storage);
    printf("PASS test_infrared_raw_append_1024_ipc\n");
}

int main(void) {
    test_buffered_append_cases();
    test_subghz_raw_write_and_playback_ipc();
    test_infrared_raw_append_1024_ipc();
    return 0;
}
