#include <furi.h>
#include <storage/storage.h>
#include <flipper_format/flipper_format.h>
#include <flipper_format/flipper_format_i.h>
#include <toolbox/stream/stream.h>
#include <toolbox/stream/buffered_file_stream.h>
#include <update_util/resources/manifest.h>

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
    size_t short_read_limit;
};

struct File {
    Storage* storage;
    MemFile* mem;
    size_t pos;
    bool open;
    FS_AccessMode access_mode;
    FS_Error error;
};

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
    file->access_mode = access_mode;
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
    assert((file->access_mode & FSAM_READ) != 0);
    if(!file->open || !file->mem) return 0;
    size_t avail = (file->pos < file->mem->size) ? (file->mem->size - file->pos) : 0;
    size_t n = bytes_to_read < avail ? bytes_to_read : avail;
    if(file->storage->short_read_limit > 0) {
        if(n > file->storage->short_read_limit) {
            n = file->storage->short_read_limit;
        }
        file->storage->short_read_limit = 0;
    }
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

static void test_buffered_backward_seek_cache(void) {
    Storage* storage = mock_storage_alloc();

    const size_t line_count = 100;
    size_t line_offsets[100];
    FuriString* content = furi_string_alloc();
    FuriString* expected = furi_string_alloc();
    FuriString* actual = furi_string_alloc();

    for(size_t i = 0; i < line_count; i++) {
        line_offsets[i] = furi_string_size(content);
        furi_string_cat_printf(
            content, "LINE_%03zu:abcdefghijklmnopqrstuvwxyz0123456789:%03zu\n", i, line_count - i);
    }
    const size_t total_size = furi_string_size(content);
    assert(total_size > 4096);
    mock_storage_seed(storage, "/lines.txt", furi_string_get_cstr(content));

    Stream* stream = buffered_file_stream_alloc(storage);
    assert(buffered_file_stream_open(stream, "/lines.txt", FSAM_READ, FSOM_OPEN_EXISTING));

    /* Read forward to EOF */
    while(stream_read_line(stream, actual)) {
    }
    assert(stream_tell(stream) == total_size);
    assert(stream_eof(stream));

    /* Backward traversal using stream_seek_to_char and StreamOffsetFromStart */
    mock_storage_reset_counters(storage);
    size_t cursor = total_size;
    for(size_t idx = line_count; idx > 0; idx--) {
        const size_t i = idx - 1;
        assert(stream_seek(stream, (int32_t)cursor, StreamOffsetFromStart));
        assert(stream_tell(stream) == cursor);
        assert(stream_eof(stream) == (cursor == total_size));

        assert(stream_seek_to_char(stream, '\n', StreamDirectionBackward));
        assert(stream_tell(stream) == cursor - 1);
        assert(!stream_eof(stream));

        if(i > 0) {
            assert(stream_seek_to_char(stream, '\n', StreamDirectionBackward));
            assert(stream_tell(stream) == line_offsets[i] - 1);
            assert(stream_seek(stream, (int32_t)line_offsets[i], StreamOffsetFromStart));
        } else {
            assert(!stream_seek_to_char(stream, '\n', StreamDirectionBackward));
            assert(stream_seek(stream, 0, StreamOffsetFromStart));
        }

        assert(stream_tell(stream) == line_offsets[i]);
        assert(!stream_eof(stream));

        furi_string_printf(
            expected, "LINE_%03zu:abcdefghijklmnopqrstuvwxyz0123456789:%03zu\n", i, line_count - i);
        assert(stream_read_line(stream, actual));
        assert(furi_string_equal(expected, actual));
        assert(stream_tell(stream) == cursor);

        cursor = line_offsets[i];
    }
    StorageCounters back_c = storage->counters;
    printf(
        "Backward seek_to_char over %zu bytes (%zu lines): %zu reads, %zu seeks\n",
        total_size,
        line_count,
        back_c.read_calls,
        back_c.seek_calls);
    fflush(stdout);
    assert(back_c.read_calls <= 50);

    /* In-cache StreamOffsetFromStart and StreamOffsetFromCurrent should trigger 0 reads/seeks */
    assert(stream_seek(stream, 2048, StreamOffsetFromStart));
    uint8_t byte = 0;
    assert(stream_read(stream, &byte, 1) == 1);
    assert(byte == (uint8_t)furi_string_get_char(content, 2048));
    mock_storage_reset_counters(storage);
    assert(stream_seek(stream, 2500, StreamOffsetFromStart));
    assert(stream_tell(stream) == 2500);
    assert(stream_seek(stream, -200, StreamOffsetFromCurrent));
    assert(stream_tell(stream) == 2300);
    assert(stream_seek(stream, 3072, StreamOffsetFromStart));
    assert(stream_tell(stream) == 3072);
    assert(stream_seek(stream, 2048, StreamOffsetFromStart));
    assert(stream_tell(stream) == 2048);
    assert(stream_read(stream, &byte, 1) == 1);
    assert(byte == (uint8_t)furi_string_get_char(content, 2048));
    assert(storage->counters.read_calls == 0);
    assert(storage->counters.seek_calls == 0);

    /* Short SD read fallback during backward aligned refill */
    storage->short_read_limit = 16;
    assert(stream_seek(stream, 500, StreamOffsetFromStart));
    assert(stream_tell(stream) == 500);
    assert(stream_read(stream, &byte, 1) == 1);
    assert(byte == (uint8_t)furi_string_get_char(content, 500));

    /* Out-of-bounds and StreamOffsetFromEnd checks */
    assert(!stream_seek(stream, -10, StreamOffsetFromStart));
    assert(stream_tell(stream) == 0);
    assert(!stream_eof(stream));

    assert(!stream_seek(stream, (int32_t)(total_size + 128), StreamOffsetFromStart));
    assert(stream_tell(stream) == total_size);
    assert(stream_eof(stream));

    assert(stream_seek(stream, 10, StreamOffsetFromStart));
    assert(stream_read(stream, &byte, 1) == 1);
    assert(!stream_seek(stream, -100, StreamOffsetFromCurrent));
    assert(stream_tell(stream) == 0);

    assert(stream_seek(stream, -12, StreamOffsetFromEnd));
    assert(stream_tell(stream) == total_size - 12);
    assert(!stream_eof(stream));

    assert(buffered_file_stream_close(stream));
    stream_free(stream);

    /* Write-only stream (FSAM_WRITE): seeking must never trigger a read */
    Stream* wstream = buffered_file_stream_alloc(storage);
    assert(buffered_file_stream_open(wstream, "/write_only.bin", FSAM_WRITE, FSOM_CREATE_ALWAYS));
    mock_storage_reset_counters(storage);
    const char* payload = "0123456789abcdef";
    assert(stream_write(wstream, (const uint8_t*)payload, 16) == 16);
    assert(stream_seek(wstream, 4, StreamOffsetFromStart));
    assert(stream_write(wstream, (const uint8_t*)"XXXX", 4) == 4);
    assert(buffered_file_stream_close(wstream));
    stream_free(wstream);
    assert(storage->counters.read_calls == 0);
    assert_file_equals(storage, "/write_only.bin", "0123XXXX89abcdef");

    furi_string_free(content);
    furi_string_free(expected);
    furi_string_free(actual);
    mock_storage_free(storage);
    printf("PASS test_buffered_backward_seek_cache\n");
}

static void test_manifest_backward_traversal_ipc(void) {
    Storage* storage = mock_storage_alloc();

    FuriString* manifest = furi_string_alloc();
    furi_string_cat_str(manifest, "V:1\nT:1700000000\n");

    const size_t dir_count = 20;
    const size_t file_count = 80;
    const size_t total_entries = 2 + dir_count + file_count;

    for(size_t i = 0; i < dir_count; i++) {
        furi_string_cat_printf(manifest, "D:apps_data/dir_%02zu/subdir_%02zu\n", i / 4, i);
    }
    for(size_t i = 0; i < file_count; i++) {
        furi_string_cat_printf(
            manifest,
            "F:%016zx%016zx:%zu:apps_data/dir_%02zu/file_%03zu.bin\n",
            i + 1,
            i * 31 + 7,
            (i + 1) * 128,
            i % 5,
            i);
    }

    const size_t manifest_len = furi_string_size(manifest);
    assert(manifest_len > 4096);
    mock_storage_seed(storage, "/Manifest", furi_string_get_cstr(manifest));

    ResourceManifestReader* reader = resource_manifest_reader_alloc(storage);
    assert(resource_manifest_reader_open(reader, "/Manifest"));

    /* Forward pass: capture all entries */
    ResourceManifestEntryType* types = calloc(total_entries, sizeof(ResourceManifestEntryType));
    uint32_t* sizes = calloc(total_entries, sizeof(uint32_t));
    FuriString** names = calloc(total_entries, sizeof(FuriString*));

    size_t forward_count = 0;
    ResourceManifestEntry* entry = NULL;
    while((entry = resource_manifest_reader_next(reader))) {
        assert(forward_count < total_entries);
        types[forward_count] = entry->type;
        sizes[forward_count] = entry->size;
        names[forward_count] = furi_string_alloc_set(entry->name);
        forward_count++;
    }
    assert(forward_count == total_entries);

    /* Backward pass: measure underlying storage reads and verify exact reverse sequence */
    mock_storage_reset_counters(storage);
    size_t backward_count = 0;
    while((entry = resource_manifest_reader_previous(reader))) {
        assert(backward_count < total_entries);
        const size_t expected_idx = total_entries - 1 - backward_count;
        assert(entry->type == types[expected_idx]);
        assert(entry->size == sizes[expected_idx]);
        assert(furi_string_equal(entry->name, names[expected_idx]));
        backward_count++;
    }
    StorageCounters back_c = storage->counters;
    assert(backward_count == total_entries);

    printf(
        "Manifest backward traversal (%zu bytes, %zu entries): %zu reads, %zu seeks\n",
        manifest_len,
        total_entries,
        back_c.read_calls,
        back_c.seek_calls);
    fflush(stdout);
    assert(back_c.read_calls <= 100);

    resource_manifest_reader_free(reader);
    for(size_t i = 0; i < total_entries; i++) {
        furi_string_free(names[i]);
    }
    free(names);
    free(sizes);
    free(types);
    furi_string_free(manifest);
    mock_storage_free(storage);
    printf("PASS test_manifest_backward_traversal_ipc\n");
}

int main(void) {
    test_buffered_append_cases();
    test_subghz_raw_write_and_playback_ipc();
    test_infrared_raw_append_1024_ipc();
    test_buffered_backward_seek_cache();
    test_manifest_backward_traversal_ipc();
    return 0;
}
