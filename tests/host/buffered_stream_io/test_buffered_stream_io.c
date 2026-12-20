#include <furi.h>
#include <core/memmgr_heap.h>
#include <storage/storage.h>
#include <flipper_format/flipper_format.h>
#include <flipper_format/flipper_format_i.h>
#include <flipper_format/flipper_format_stream.h>
#include <toolbox/stream/stream.h>
#include <toolbox/stream/file_stream.h>
#include <toolbox/stream/buffered_file_stream.h>
#include <update_util/resources/manifest.h>
#include <helpers/nfc_emv_parser.h>
#include <helpers/protocol_support/emv/emv_render.h>
#include <bit_lib.h>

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
    size_t open_calls;
    size_t close_calls;
    size_t remove_calls;
    size_t truncate_calls;
    size_t scratch_open_calls;
    size_t scratch_remove_calls;
    size_t write_calls;
    size_t read_calls;
    size_t seek_calls;
    size_t tell_calls;
    size_t size_calls;
    size_t eof_calls;
    size_t bytes_read;
    size_t bytes_written;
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

size_t memmgr_heap_get_max_free_block(void) {
    return 65536;
}

static Storage* g_record_storage = NULL;

void* furi_record_open(const char* name) {
    assert(strcmp(name, RECORD_STORAGE) == 0);
    assert(g_record_storage != NULL);
    return g_record_storage;
}

void furi_record_close(const char* name) {
    assert(strcmp(name, RECORD_STORAGE) == 0);
}

void nfc_render_emv_name(const char* data, FuriString* str) {
    if(data && data[0]) {
        furi_string_cat_printf(str, "%s\n", data);
    }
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
    if(file && file->open) {
        storage_file_close(file);
    }
    free(file);
}

bool storage_file_open(
    File* file,
    const char* path,
    FS_AccessMode access_mode,
    FS_OpenMode open_mode) {
    (void)access_mode;
    file->storage->counters.open_calls++;
    if(strstr(path, ".scratch") != NULL) {
        file->storage->counters.scratch_open_calls++;
    }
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
    file->storage->counters.close_calls++;
    file->open = false;
    file->mem = NULL;
    file->pos = 0;
    return true;
}

FS_Error storage_file_get_error(File* file) {
    return file->error;
}

bool storage_file_eof(File* file) {
    file->storage->counters.eof_calls++;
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
    file->storage->counters.truncate_calls++;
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
        file->storage->counters.bytes_read += n;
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
        file->storage->counters.bytes_written += bytes_to_write;
    }
    return bytes_to_write;
}

FS_Error storage_common_remove(Storage* storage, const char* path) {
    storage->counters.remove_calls++;
    if(strstr(path, ".scratch") != NULL) {
        storage->counters.scratch_remove_calls++;
    }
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
        "Multi-key parse (%zu bytes, %zu keys): unbuffered=(%zu reads, %zu seeks, %zu tells, %zu sizes, %zu eofs), "
        "flipper_format_file_alloc=(%zu reads, %zu seeks, %zu tells, %zu sizes, %zu eofs)\n",
        file_size,
        key_count * 3 + 2,
        unbuf.read_calls,
        unbuf.seek_calls,
        unbuf.tell_calls,
        unbuf.size_calls,
        unbuf.eof_calls,
        buf.read_calls,
        buf.seek_calls,
        buf.tell_calls,
        buf.size_calls,
        buf.eof_calls);
    fflush(stdout);

    /* Unbuffered baseline must show the multi-IPC-per-token pathology */
    assert(unbuf.seek_calls >= key_count * 3);
    assert(unbuf.read_calls >= key_count * 3);
    assert(unbuf.eof_calls >= key_count * 3);

    /* Buffered flipper_format_file_alloc must coalesce reads and keep in-cache seeks/EOFs out of StorageSrv */
    assert(buf.read_calls * 10 < unbuf.read_calls);
    assert(buf.seek_calls * 20 < unbuf.seek_calls);
    assert(buf.eof_calls <= 2);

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
        "Single-block multi-key parse (18 keys): flipper_format_file_alloc=(%zu reads, %zu seeks, %zu eofs)\n",
        small_buf.read_calls,
        small_buf.seek_calls,
        small_buf.eof_calls);
    fflush(stdout);
    assert(small_buf.read_calls == 1);
    assert(small_buf.seek_calls == 0);
    assert(small_buf.eof_calls <= 1);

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

static void test_file_stream_tail_fast_path_benchmark(void) {
    Storage* storage = mock_storage_alloc();

    /* Workload 1: 100 sequential 13-byte EOF appends via stream_insert_string (keys_dict pattern) */
    mock_storage_seed(storage, "/keys.dict", "");
    Stream* dict = buffered_file_stream_alloc(storage);
    assert(buffered_file_stream_open(dict, "/keys.dict", FSAM_READ_WRITE, FSOM_OPEN_EXISTING));
    FuriString* key = furi_string_alloc();
    FuriString* expected_dict = furi_string_alloc();
    mock_storage_reset_counters(storage);
    for(size_t i = 0; i < 100; i++) {
        furi_string_printf(key, "%012zX\n", i);
        assert(furi_string_size(key) == 13);
        furi_string_cat(expected_dict, key);
        assert(stream_seek(dict, 0, StreamOffsetFromEnd));
        assert(stream_insert_string(dict, key));
    }
    StorageCounters w1 = storage->counters;
    assert(buffered_file_stream_close(dict));
    stream_free(dict);
    assert_file_equals(storage, "/keys.dict", furi_string_get_cstr(expected_dict));
    furi_string_free(key);
    furi_string_free(expected_dict);

    /* Workload 2: 4 KiB file tail update via flipper_format_stream_delete_key_and_write */
    FuriString* ff_content = furi_string_alloc_set("Filetype: Tail Bench\nVersion: 1\n");
    for(size_t i = 0; i < 160; i++) {
        furi_string_cat_printf(ff_content, "Pad_%03zu: 0123456789abcdef\n", i);
    }
    assert(furi_string_size(ff_content) >= 4096);
    FuriString* ff_expected = furi_string_alloc_set(ff_content);
    furi_string_cat_str(ff_content, "LastKey: old_value_12345\n");
    furi_string_cat_str(ff_expected, "LastKey: updated_tail_val\n");
    mock_storage_seed(storage, "/tail_4k.fff", furi_string_get_cstr(ff_content));

    Stream* ff_stream = buffered_file_stream_alloc(storage);
    assert(
        buffered_file_stream_open(ff_stream, "/tail_4k.fff", FSAM_READ_WRITE, FSOM_OPEN_EXISTING));
    const char* new_tail_val = "updated_tail_val";
    FlipperStreamWriteData write_data = {
        .key = "LastKey",
        .type = FlipperStreamValueStr,
        .data = new_tail_val,
        .data_size = 1,
    };
    mock_storage_reset_counters(storage);
    assert(flipper_format_stream_delete_key_and_write(ff_stream, &write_data, false));
    StorageCounters w2 = storage->counters;
    assert(buffered_file_stream_close(ff_stream));
    stream_free(ff_stream);
    assert_file_equals(storage, "/tail_4k.fff", furi_string_get_cstr(ff_expected));
    furi_string_free(ff_content);
    furi_string_free(ff_expected);

    /* Workload 3: 4 KiB file tail delete via stream_delete */
    char buf_4k[4097];
    memset(buf_4k, 'A', 4096);
    buf_4k[4096] = '\0';
    mock_storage_seed(storage, "/del_4k.bin", buf_4k);
    Stream* del_stream = file_stream_alloc(storage);
    assert(file_stream_open(del_stream, "/del_4k.bin", FSAM_READ_WRITE, FSOM_OPEN_EXISTING));
    assert(stream_seek(del_stream, 4096 - 64, StreamOffsetFromStart));
    mock_storage_reset_counters(storage);
    assert(stream_delete(del_stream, 64));
    StorageCounters w3 = storage->counters;
    assert(stream_size(del_stream) == 4096 - 64);
    assert(stream_tell(del_stream) == 4096 - 64);
    assert(stream_eof(del_stream));
    assert(file_stream_close(del_stream));
    stream_free(del_stream);
    buf_4k[4096 - 64] = '\0';
    assert_file_equals(storage, "/del_4k.bin", buf_4k);

    printf(
        "Benchmark W1 (100x13B EOF append): opens=%zu (scratch=%zu), removes=%zu (scratch=%zu), "
        "truncates=%zu, reads=%zu (%zu B), writes=%zu (%zu B)\n",
        w1.open_calls,
        w1.scratch_open_calls,
        w1.remove_calls,
        w1.scratch_remove_calls,
        w1.truncate_calls,
        w1.read_calls,
        w1.bytes_read,
        w1.write_calls,
        w1.bytes_written);
    printf(
        "Benchmark W2 (4KiB tail update): opens=%zu (scratch=%zu), removes=%zu (scratch=%zu), "
        "truncates=%zu, reads=%zu (%zu B), writes=%zu (%zu B)\n",
        w2.open_calls,
        w2.scratch_open_calls,
        w2.remove_calls,
        w2.scratch_remove_calls,
        w2.truncate_calls,
        w2.read_calls,
        w2.bytes_read,
        w2.write_calls,
        w2.bytes_written);
    printf(
        "Benchmark W3 (4KiB tail delete): opens=%zu (scratch=%zu), removes=%zu (scratch=%zu), "
        "truncates=%zu, reads=%zu (%zu B), writes=%zu (%zu B)\n",
        w3.open_calls,
        w3.scratch_open_calls,
        w3.remove_calls,
        w3.scratch_remove_calls,
        w3.truncate_calls,
        w3.read_calls,
        w3.bytes_read,
        w3.write_calls,
        w3.bytes_written);
    fflush(stdout);

    /* Confirm post-patch fast path invariants */
    assert(w1.scratch_open_calls == 0);
    assert(w1.scratch_remove_calls == 0);
    assert(w1.truncate_calls == 0);
    assert(w1.bytes_read == 0);
    assert(w1.bytes_written == 100 * 13);

    assert(w2.scratch_open_calls == 0);
    assert(w2.scratch_remove_calls == 0);
    assert(w2.truncate_calls == 0);
    assert(w2.bytes_written == strlen("LastKey: updated_tail_val\n"));

    assert(w3.scratch_open_calls == 0);
    assert(w3.scratch_remove_calls == 0);
    assert(w3.truncate_calls == 1);
    assert(w3.bytes_read == 0);
    assert(w3.bytes_written == 0);

    mock_storage_free(storage);
    printf("PASS test_file_stream_tail_fast_path_benchmark\n");
}

static bool failing_partial_write_cb(Stream* stream, const void* ctx) {
    const char* partial = (const char*)ctx;
    size_t len = strlen(partial);
    assert(stream_write(stream, (const uint8_t*)partial, len) == len);
    return false;
}

static Stream* open_test_stream(Storage* storage, const char* path, bool buffered) {
    Stream* stream = buffered ? buffered_file_stream_alloc(storage) : file_stream_alloc(storage);
    bool ok = buffered ?
                  buffered_file_stream_open(stream, path, FSAM_READ_WRITE, FSOM_OPEN_EXISTING) :
                  file_stream_open(stream, path, FSAM_READ_WRITE, FSOM_OPEN_EXISTING);
    assert(ok);
    return stream;
}

static void close_and_free_test_stream(Stream* stream, bool buffered) {
    assert(buffered ? buffered_file_stream_close(stream) : file_stream_close(stream));
    stream_free(stream);
}

static void run_tail_fast_path_regressions_for_stream(bool buffered) {
    Storage* storage = mock_storage_alloc();

    /* 1. Pure EOF append on empty file */
    mock_storage_seed(storage, "/empty.txt", "");
    Stream* stream = open_test_stream(storage, "/empty.txt", buffered);
    FuriString* s = furi_string_alloc_set("first_entry\n");
    mock_storage_reset_counters(storage);
    assert(stream_insert_string(stream, s));
    assert(storage->counters.scratch_open_calls == 0);
    assert(storage->counters.scratch_remove_calls == 0);
    assert(storage->counters.truncate_calls == 0);
    assert(storage->counters.bytes_read == 0);
    assert(storage->counters.bytes_written == furi_string_size(s));
    assert(stream_size(stream) == 12);
    assert(stream_tell(stream) == 12);
    assert(stream_eof(stream));

    /* 2. Pure EOF append on non-empty file */
    furi_string_set_str(s, "second_entry\n");
    mock_storage_reset_counters(storage);
    assert(stream_insert_string(stream, s));
    assert(storage->counters.scratch_open_calls == 0);
    assert(storage->counters.scratch_remove_calls == 0);
    assert(storage->counters.truncate_calls == 0);
    assert(storage->counters.bytes_read == 0);
    assert(storage->counters.bytes_written == furi_string_size(s));
    assert(stream_size(stream) == 25);
    assert(stream_tell(stream) == 25);
    assert(stream_eof(stream));
    close_and_free_test_stream(stream, buffered);
    assert_file_equals(storage, "/empty.txt", "first_entry\nsecond_entry\n");

    /* 3. Tail delete (write_callback == NULL) calls truncate and removes stale trailing bytes */
    mock_storage_seed(storage, "/tail_ops.txt", "0123456789abcdefghij");
    stream = open_test_stream(storage, "/tail_ops.txt", buffered);
    assert(stream_seek(stream, 10, StreamOffsetFromStart));
    mock_storage_reset_counters(storage);
    assert(stream_delete(stream, 999));
    assert(storage->counters.scratch_open_calls == 0);
    assert(storage->counters.scratch_remove_calls == 0);
    assert(storage->counters.truncate_calls == 1);
    assert(storage->counters.bytes_read == 0);
    assert(storage->counters.bytes_written == 0);
    assert(stream_size(stream) == 10);
    assert(stream_tell(stream) == 10);
    assert(stream_eof(stream));
    close_and_free_test_stream(stream, buffered);
    assert_file_equals(storage, "/tail_ops.txt", "0123456789");

    /* 4. Shrinking tail replacement calls truncate and removes stale trailing bytes */
    stream = open_test_stream(storage, "/tail_ops.txt", buffered);
    assert(stream_seek(stream, 4, StreamOffsetFromStart));
    mock_storage_reset_counters(storage);
    assert(stream_delete_and_insert_cstring(stream, 6, "XY"));
    assert(storage->counters.scratch_open_calls == 0);
    assert(storage->counters.scratch_remove_calls == 0);
    assert(storage->counters.truncate_calls == 1);
    assert(storage->counters.bytes_read == 6); /* replaced tail kept for undo */
    assert(storage->counters.bytes_written == 2);
    assert(stream_size(stream) == 6);
    assert(stream_tell(stream) == 6);
    assert(stream_eof(stream));
    close_and_free_test_stream(stream, buffered);
    assert_file_equals(storage, "/tail_ops.txt", "0123XY");

    /* 5. Growing tail replacement overwrites tail without calling truncate */
    stream = open_test_stream(storage, "/tail_ops.txt", buffered);
    assert(stream_seek(stream, 4, StreamOffsetFromStart));
    mock_storage_reset_counters(storage);
    assert(stream_delete_and_insert_cstring(stream, 2, "ABCDEFGH"));
    assert(storage->counters.scratch_open_calls == 0);
    assert(storage->counters.scratch_remove_calls == 0);
    assert(storage->counters.truncate_calls == 0);
    assert(storage->counters.bytes_read == 2);
    assert(storage->counters.bytes_written == 8);
    assert(stream_size(stream) == 12);
    assert(stream_tell(stream) == 12);
    assert(stream_eof(stream));

    /* 6. Same-size tail replacement overwrites tail without calling truncate */
    assert(stream_seek(stream, 8, StreamOffsetFromStart));
    mock_storage_reset_counters(storage);
    assert(stream_delete_and_insert_cstring(stream, 4, "WXYZ"));
    assert(storage->counters.scratch_open_calls == 0);
    assert(storage->counters.scratch_remove_calls == 0);
    assert(storage->counters.truncate_calls == 0);
    assert(storage->counters.bytes_read == 4);
    assert(storage->counters.bytes_written == 4);
    assert(stream_size(stream) == 12);
    assert(stream_tell(stream) == 12);
    assert(stream_eof(stream));
    close_and_free_test_stream(stream, buffered);
    assert_file_equals(storage, "/tail_ops.txt", "0123ABCDWXYZ");

    /* 7. Failed write_callback on pure EOF append restores original file size via truncate */
    stream = open_test_stream(storage, "/tail_ops.txt", buffered);
    assert(stream_seek(stream, 0, StreamOffsetFromEnd));
    mock_storage_reset_counters(storage);
    assert(!stream_delete_and_insert(stream, 0, failing_partial_write_cb, "PARTIAL_GARBAGE"));
    assert(storage->counters.scratch_open_calls == 0);
    assert(storage->counters.scratch_remove_calls == 0);
    assert(storage->counters.truncate_calls == 1);
    assert(stream_size(stream) == 12);
    assert(stream_tell(stream) == 12);
    assert(stream_eof(stream));
    close_and_free_test_stream(stream, buffered);
    assert_file_equals(storage, "/tail_ops.txt", "0123ABCDWXYZ");

    /* 7b. Failed write_callback while replacing the tail puts the old tail back */
    stream = open_test_stream(storage, "/tail_ops.txt", buffered);
    assert(stream_seek(stream, 4, StreamOffsetFromStart));
    mock_storage_reset_counters(storage);
    /* Partial write longer than the replaced tail */
    assert(!stream_delete_and_insert(stream, 8, failing_partial_write_cb, "PARTIAL_GARBAGE"));
    assert(storage->counters.scratch_open_calls == 0);
    assert(stream_size(stream) == 12);
    assert(stream_tell(stream) == 4);
    close_and_free_test_stream(stream, buffered);
    assert_file_equals(storage, "/tail_ops.txt", "0123ABCDWXYZ");
    /* Partial write shorter than the replaced tail */
    stream = open_test_stream(storage, "/tail_ops.txt", buffered);
    assert(stream_seek(stream, 2, StreamOffsetFromStart));
    assert(!stream_delete_and_insert(stream, 10, failing_partial_write_cb, "zz"));
    assert(stream_size(stream) == 12);
    close_and_free_test_stream(stream, buffered);
    assert_file_equals(storage, "/tail_ops.txt", "0123ABCDWXYZ");

    /* 7c. A tail too big to keep in RAM takes the scratch path, and a failed write keeps it */
    {
        char big[700];
        memset(big, 'q', sizeof(big) - 1);
        big[sizeof(big) - 1] = '\0';
        mock_storage_seed(storage, "/big_tail.txt", big);
        stream = open_test_stream(storage, "/big_tail.txt", buffered);
        mock_storage_reset_counters(storage);
        assert(!stream_delete_and_insert(stream, 699, failing_partial_write_cb, "PARTIAL"));
        assert(storage->counters.scratch_open_calls == 1);
        close_and_free_test_stream(stream, buffered);
        assert_file_equals(storage, "/big_tail.txt", big);
    }

    /* 8. Mid-file insert, mid-file delete, and mid-file replace use scratchpad and preserve tail */
    stream = open_test_stream(storage, "/tail_ops.txt", buffered);
    assert(stream_seek(stream, 4, StreamOffsetFromStart));
    mock_storage_reset_counters(storage);
    assert(stream_insert_cstring(stream, "__"));
    assert(storage->counters.scratch_open_calls == 1);
    assert(storage->counters.scratch_remove_calls == 1);
    assert(stream_size(stream) == 14);
    assert(stream_tell(stream) == 6);
    assert(!stream_eof(stream));

    mock_storage_reset_counters(storage);
    assert(stream_delete(stream, 4));
    assert(storage->counters.scratch_open_calls == 1);
    assert(storage->counters.scratch_remove_calls == 1);
    assert(stream_size(stream) == 10);
    assert(stream_tell(stream) == 6);
    assert(!stream_eof(stream));

    mock_storage_reset_counters(storage);
    assert(stream_delete_and_insert_cstring(stream, 2, "1234"));
    assert(storage->counters.scratch_open_calls == 1);
    assert(storage->counters.scratch_remove_calls == 1);
    assert(stream_size(stream) == 12);
    assert(stream_tell(stream) == 10);
    assert(!stream_eof(stream));
    close_and_free_test_stream(stream, buffered);
    assert_file_equals(storage, "/tail_ops.txt", "0123__1234YZ");

    /* 9. Buffered dirty-write flush before tail insert */
    if(buffered) {
        mock_storage_seed(storage, "/dirty_tail.txt", "HEAD");
        stream = open_test_stream(storage, "/dirty_tail.txt", true);
        assert(stream_seek(stream, 0, StreamOffsetFromEnd));
        assert(stream_write_cstring(stream, "_BUF") == 4);
        mock_storage_reset_counters(storage);
        assert(stream_insert_cstring(stream, "_TAIL"));
        assert(storage->counters.scratch_open_calls == 0);
        assert(storage->counters.scratch_remove_calls == 0);
        assert(storage->counters.truncate_calls == 0);
        assert(stream_size(stream) == 13);
        assert(stream_tell(stream) == 13);
        assert(stream_eof(stream));
        close_and_free_test_stream(stream, true);
        assert_file_equals(storage, "/dirty_tail.txt", "HEAD_BUF_TAIL");
    }

    furi_string_free(s);
    mock_storage_free(storage);
}

static void test_file_stream_tail_fast_path_regressions(void) {
    run_tail_fast_path_regressions_for_stream(false);
    run_tail_fast_path_regressions_for_stream(true);
    printf("PASS test_file_stream_tail_fast_path_regressions\n");
}

static void test_buffered_file_stream_eof_short_circuit(void) {
    Storage* storage = mock_storage_alloc();

    /* 1. Read mode: unread bytes in StreamCache must return false with 0 eof_calls */
    FuriString* content = furi_string_alloc();
    for(size_t i = 0; i < 64; i++) {
        furi_string_cat_printf(content, "LINE_%02zu: payload_value_%02zu\n", i, i);
    }
    assert(furi_string_size(content) > 1024);
    mock_storage_seed(storage, "/eof_read.txt", furi_string_get_cstr(content));
    furi_string_free(content);

    Stream* stream = buffered_file_stream_alloc(storage);
    assert(buffered_file_stream_open(stream, "/eof_read.txt", FSAM_READ, FSOM_OPEN_EXISTING));
    uint8_t first = 0;
    assert(stream_read(stream, &first, 1) == 1);

    mock_storage_reset_counters(storage);
    for(size_t i = 0; i < 50; i++) {
        assert(!stream_eof(stream));
    }
    assert(storage->counters.eof_calls == 0);

    /* Reading the remainder until EOF should only hit storage_file_eof at cache end / EOF */
    FuriString* line = furi_string_alloc();
    while(!stream_eof(stream)) {
        assert(stream_read_line(stream, line));
    }
    assert(stream_eof(stream));
    assert(storage->counters.eof_calls <= 3);
    furi_string_free(line);
    assert(buffered_file_stream_close(stream));
    stream_free(stream);

    /* 2. Write mode (sync_pending == true):
     *    - remaining_size > 0 must NOT call storage_file_eof
     *    - remaining_size == 0 calls storage_file_eof and preserves exact EOF result */
    mock_storage_seed(storage, "/eof_write.txt", "0123456789abcdef");
    stream = buffered_file_stream_alloc(storage);
    assert(
        buffered_file_stream_open(stream, "/eof_write.txt", FSAM_READ_WRITE, FSOM_OPEN_EXISTING));
    /* Overwrite at start: remaining_size > 0, sync_pending == true */
    assert(stream_write(stream, (const uint8_t*)"AB", 2) == 2);
    mock_storage_reset_counters(storage);
    assert(stream_eof(stream));
    assert(storage->counters.eof_calls == 0);

    /* Seek to end and append: remaining_size == 0, sync_pending == true */
    assert(stream_seek(stream, 0, StreamOffsetFromEnd));
    assert(stream_write(stream, (const uint8_t*)"XYZ", 3) == 3);
    mock_storage_reset_counters(storage);
    assert(stream_eof(stream));
    assert(storage->counters.eof_calls == 1);
    assert(buffered_file_stream_close(stream));
    stream_free(stream);
    assert_file_equals(storage, "/eof_write.txt", "AB23456789abcdefXYZ");

    mock_storage_free(storage);
    printf("PASS test_buffered_file_stream_eof_short_circuit\n");
}

static void mock_storage_seed_from_host_file(
    Storage* storage,
    const char* mock_path,
    const char* host_path) {
    FILE* f = fopen(host_path, "rb");
    assert(f != NULL);
    assert(fseek(f, 0, SEEK_END) == 0);
    long sz = ftell(f);
    assert(sz >= 0);
    assert(fseek(f, 0, SEEK_SET) == 0);
    char* buf = malloc((size_t)sz + 1);
    assert(buf != NULL);
    assert(fread(buf, 1, (size_t)sz, f) == (size_t)sz);
    buf[sz] = '\0';
    fclose(f);
    mock_storage_seed(storage, mock_path, buf);
    free(buf);
}

static void reference_render_emv_transactions(
    Storage* storage,
    const EmvApplication* apl,
    FuriString* str) {
    if(apl->transaction_counter)
        furi_string_cat_printf(str, "Transactions count: %d\n", apl->transaction_counter);
    if(apl->last_online_atc)
        furi_string_cat_printf(str, "Last Online ATC: %d\n", apl->last_online_atc);

    const uint8_t len = apl->active_tr;
    if(!len) {
        furi_string_cat_printf(str, "No transactions info\n");
        return;
    }

    FuriString* tmp = furi_string_alloc();
    furi_string_cat_printf(str, "Transactions:\n");
    for(int i = 0; i < len; i++) {
        if((!apl->trans[i].date) && (!apl->trans[i].amount)) continue;
        furi_string_cat_printf(str, "\e#%d: ", apl->trans[i].atc);

        if(!apl->trans[i].amount) {
            furi_string_cat_printf(str, "???");
        } else {
            uint8_t amount_bytes[6];
            bit_lib_num_to_bytes_le(apl->trans[i].amount, 6, amount_bytes);
            bool junk = false;
            uint64_t amount = bit_lib_bytes_to_num_bcd(amount_bytes, 6, &junk);
            uint8_t amount_cents = amount % 100;
            furi_string_cat_printf(str, "%llu.%02u", amount / 100, amount_cents);
        }

        if(apl->trans[i].currency) {
            furi_string_set_str(tmp, "UNK");
            nfc_emv_parser_get_currency_name(storage, apl->trans[i].currency, tmp);
            furi_string_cat_printf(str, " %s\n", furi_string_get_cstr(tmp));
        }

        if(apl->trans[i].country) {
            furi_string_set_str(tmp, "UNK");
            nfc_emv_parser_get_country_name(storage, apl->trans[i].country, tmp);
            furi_string_cat_printf(str, "Country: %s\n", furi_string_get_cstr(tmp));
        }

        if(apl->trans[i].date)
            furi_string_cat_printf(
                str,
                "%02lx.%02lx.%02lx  ",
                apl->trans[i].date >> 16,
                (apl->trans[i].date >> 8) & 0xff,
                apl->trans[i].date & 0xff);

        if(apl->trans[i].time)
            furi_string_cat_printf(
                str,
                "%02lx:%02lx:%02lx",
                apl->trans[i].time & 0xff,
                (apl->trans[i].time >> 8) & 0xff,
                apl->trans[i].time >> 16);

        furi_string_cat_printf(str, "\n");
    }
    furi_string_free(tmp);
}

static void test_emv_transactions_batch_lookup_and_render(void) {
    Storage* storage = mock_storage_alloc();
    g_record_storage = storage;

    mock_storage_seed_from_host_file(
        storage,
        EXT_PATH("nfc/assets/currency_code.nfc"),
        FLIPWARE_ROOT "/applications/main/nfc/resources/nfc/assets/currency_code.nfc");
    mock_storage_seed_from_host_file(
        storage,
        EXT_PATH("nfc/assets/country_code.nfc"),
        FLIPWARE_ROOT "/applications/main/nfc/resources/nfc/assets/country_code.nfc");
    mock_storage_seed(
        storage,
        EXT_PATH("nfc/assets/aid.nfc"),
        "Filetype: Flipper EMV resources\nVersion: 1\nA0000000031010: Visa\n");

    FuriString* actual = furi_string_alloc();
    FuriString* expected = furi_string_alloc();

    /* 1. Worst-case 16 distinct transactions spanning all 5 cache blocks across both files
     *    (reaches second-to-last lines 0x0012=DZD and 0x0887=YEM in the final cache blocks). */
    const uint16_t cur16[16] = {
        0x0840,
        0x0978,
        0x0826,
        0x0392,
        0x0756,
        0x0124,
        0x0036,
        0x0643,
        0x0986,
        0x0985,
        0x0949,
        0x0702,
        0x0484,
        0x0578,
        0x0032,
        0x0012,
    };
    const uint16_t ctry16[16] = {
        0x0004,
        0x0036,
        0x0076,
        0x0124,
        0x0156,
        0x0250,
        0x0276,
        0x0392,
        0x0484,
        0x0528,
        0x0616,
        0x0756,
        0x0826,
        0x0840,
        0x0882,
        0x0887,
    };
    EmvApplication apl;
    memset(&apl, 0, sizeof(apl));
    apl.transaction_counter = 42;
    apl.last_online_atc = 40;
    apl.active_tr = 16;
    for(uint8_t i = 0; i < 16; i++) {
        apl.trans[i].atc = 100 + i;
        apl.trans[i].amount = 0x000000001234ULL + (uint64_t)i;
        apl.trans[i].currency = cur16[i];
        apl.trans[i].country = ctry16[i];
        apl.trans[i].date = 0x240501 + i;
        apl.trans[i].time = 0x123456;
    }

    mock_storage_reset_counters(storage);
    nfc_render_emv_transactions(&apl, actual);
    StorageCounters c16 = storage->counters;
    printf(
        "EMV 16-transaction render: opens=%zu, closes=%zu, reads=%zu, eofs=%zu, seeks=%zu\n",
        c16.open_calls,
        c16.close_calls,
        c16.read_calls,
        c16.eof_calls,
        c16.seek_calls);
    fflush(stdout);
    assert(c16.open_calls <= 2);
    assert(c16.close_calls <= 2);
    assert(c16.read_calls <= 5);
    assert(c16.eof_calls <= 2);

    reference_render_emv_transactions(storage, &apl, expected);
    assert(furi_string_equal(actual, expected));

    /* 2. Zero transactions: 0 file opens/reads/eofs */
    memset(&apl, 0, sizeof(apl));
    apl.active_tr = 0;
    furi_string_reset(actual);
    furi_string_reset(expected);
    mock_storage_reset_counters(storage);
    nfc_render_emv_transactions(&apl, actual);
    assert(storage->counters.open_calls == 0);
    assert(storage->counters.read_calls == 0);
    assert(storage->counters.eof_calls == 0);
    reference_render_emv_transactions(storage, &apl, expected);
    assert(furi_string_equal(actual, expected));

    /* 3. Duplicate codes, missing codes, zero codes, and skipped transactions (no date & no amount) */
    memset(&apl, 0, sizeof(apl));
    apl.active_tr = 6;
    /* [0] repeated USD/USA */
    apl.trans[0].atc = 1;
    apl.trans[0].amount = 0x000000000500ULL;
    apl.trans[0].currency = 0x0840;
    apl.trans[0].country = 0x0840;
    apl.trans[0].date = 0x240101;
    /* [1] duplicate USD/USA with missing amount (prints ???) */
    apl.trans[1].atc = 2;
    apl.trans[1].amount = 0;
    apl.trans[1].currency = 0x0840;
    apl.trans[1].country = 0x0840;
    apl.trans[1].date = 0x240102;
    /* [2] unknown currency & country -> UNK */
    apl.trans[2].atc = 3;
    apl.trans[2].amount = 0x000000009999ULL;
    apl.trans[2].currency = 0x9999;
    apl.trans[2].country = 0x9998;
    apl.trans[2].date = 0x240103;
    /* [3] zero currency & zero country */
    apl.trans[3].atc = 4;
    apl.trans[3].amount = 0x000000000100ULL;
    apl.trans[3].currency = 0;
    apl.trans[3].country = 0;
    apl.trans[3].date = 0x240104;
    /* [4] skipped: no date and no amount, even though currency/country are set */
    apl.trans[4].atc = 5;
    apl.trans[4].amount = 0;
    apl.trans[4].date = 0;
    apl.trans[4].currency = 0x0978;
    apl.trans[4].country = 0x0250;
    /* [5] last-line codes without trailing newline (0x0008=ALL, 0x0894=ZMB) */
    apl.trans[5].atc = 6;
    apl.trans[5].amount = 0x000000000250ULL;
    apl.trans[5].currency = 0x0008;
    apl.trans[5].country = 0x0894;
    apl.trans[5].date = 0x240105;

    furi_string_reset(actual);
    furi_string_reset(expected);
    mock_storage_reset_counters(storage);
    nfc_render_emv_transactions(&apl, actual);
    assert(storage->counters.open_calls <= 2);
    assert(storage->counters.close_calls <= 2);
    assert(storage->counters.read_calls <= 7);
    assert(storage->counters.eof_calls <= 4);
    reference_render_emv_transactions(storage, &apl, expected);
    assert(furi_string_equal(actual, expected));
    assert(strstr(furi_string_get_cstr(actual), "UNK") != NULL);
    assert(strstr(furi_string_get_cstr(actual), "ALL") != NULL);
    assert(strstr(furi_string_get_cstr(actual), "ZMB") != NULL);

    /* 4. All transactions skipped or having zero codes: 0 file opens */
    memset(&apl, 0, sizeof(apl));
    apl.active_tr = 2;
    apl.trans[0].currency = 0x0840; /* skipped because date == 0 && amount == 0 */
    apl.trans[1].amount = 0x000000000100ULL;
    apl.trans[1].currency = 0;
    apl.trans[1].country = 0;
    furi_string_reset(actual);
    furi_string_reset(expected);
    mock_storage_reset_counters(storage);
    nfc_render_emv_transactions(&apl, actual);
    assert(storage->counters.open_calls == 0);
    assert(storage->counters.read_calls == 0);
    assert(storage->counters.eof_calls == 0);
    reference_render_emv_transactions(storage, &apl, expected);
    assert(furi_string_equal(actual, expected));

    /* 5. Existing single-code parser APIs remain compatible */
    FuriString* single = furi_string_alloc_set("KEEP");
    assert(!nfc_emv_parser_get_currency_name(storage, 0x9999, single));
    assert(furi_string_cmp_str(single, "KEEP") == 0);
    assert(nfc_emv_parser_get_currency_name(storage, 0x0840, single));
    assert(furi_string_cmp_str(single, "USD") == 0);
    assert(nfc_emv_parser_get_country_name(storage, 0x0894, single));
    assert(furi_string_cmp_str(single, "ZMB") == 0);
    const uint8_t visa_aid[] = {0xA0, 0x00, 0x00, 0x00, 0x03, 0x10, 0x10};
    assert(nfc_emv_parser_get_aid_name(storage, visa_aid, sizeof(visa_aid), single));
    assert(furi_string_cmp_str(single, "Visa") == 0);
    furi_string_free(single);

    furi_string_free(actual);
    furi_string_free(expected);
    g_record_storage = NULL;
    mock_storage_free(storage);
    printf("PASS test_emv_transactions_batch_lookup_and_render\n");
}

static size_t storage_total_ipcs(const StorageCounters* c) {
    return c->read_calls + c->seek_calls + c->tell_calls + c->size_calls + c->eof_calls;
}

static void test_stream_cache_sliding_overlap_and_eof(void) {
    Storage* storage = mock_storage_alloc();

    /* 1. 32-byte read-and-rewind loop across 1024-byte boundaries and EOF */
    const size_t total_size = 4100;
    char* payload = malloc(total_size + 1);
    assert(payload != NULL);
    for(size_t i = 0; i < total_size; i++) {
        payload[i] = (char)('A' + ((i * 7 + (i / 256)) % 26));
    }
    payload[total_size] = '\0';
    mock_storage_seed(storage, "/sliding_4k.bin", payload);

    Stream* stream = buffered_file_stream_alloc(storage);
    assert(buffered_file_stream_open(stream, "/sliding_4k.bin", FSAM_READ, FSOM_OPEN_EXISTING));
    mock_storage_reset_counters(storage);

    uint8_t buf[32];
    size_t pos = 0;
    while(pos < total_size) {
        const size_t got = stream_read(stream, buf, sizeof(buf));
        const size_t expected_got = (total_size - pos < sizeof(buf)) ? (total_size - pos) :
                                                                       sizeof(buf);
        assert(got == expected_got);
        assert(memcmp(buf, payload + pos, got) == 0);

        const size_t step = (got < 3) ? got : 3;
        const int32_t rewind = -((int32_t)(got - step));
        if(rewind != 0) {
            assert(stream_seek(stream, rewind, StreamOffsetFromCurrent));
        }
        pos += step;
    }

    StorageCounters c = storage->counters;
    printf(
        "Sliding 32B read-and-rewind (4100 B): reads=%zu, seeks=%zu, tells=%zu, sizes=%zu, eofs=%zu\n",
        c.read_calls,
        c.seek_calls,
        c.tell_calls,
        c.size_calls,
        c.eof_calls);
    assert(c.seek_calls == 0);
    assert(c.tell_calls == 0);
    assert(c.size_calls == 0);
    /* Ideal ceil(4100/1024)=5; sliding 1+ceil((4100-1024)/960)=5 (+1 EOF read = 6) */
    assert(c.read_calls <= 6);

    /* 2. Extra read at EOF must preserve cache for backward seeks within 32B of EOF */
    mock_storage_reset_counters(storage);
    assert(stream_read(stream, buf, sizeof(buf)) == 0);
    assert(stream_eof(stream));
    assert(stream_seek(stream, -32, StreamOffsetFromCurrent));
    assert(!stream_eof(stream));
    assert(stream_read(stream, buf, 32) == 32);
    assert(memcmp(buf, payload + total_size - 32, 32) == 0);
    assert(stream_eof(stream));
    assert(storage->counters.seek_calls == 0);
    assert(storage->counters.read_calls == 0); /* read_eof already set; zero redundant EOF reads */

    assert(buffered_file_stream_close(stream));
    stream_free(stream);

    /* 3. Boundary file sizes: 50 (<64), 1024 (exact block), 1025 (block+1), 1040 (block+16) */
    const size_t edge_sizes[] = {50, 1024, 1025, 1040};
    for(size_t s = 0; s < sizeof(edge_sizes) / sizeof(edge_sizes[0]); s++) {
        const size_t sz = edge_sizes[s];
        char* edge = malloc(sz + 1);
        for(size_t i = 0; i < sz; i++) {
            edge[i] = (char)('0' + (i % 10));
        }
        edge[sz] = '\0';
        mock_storage_seed(storage, "/sliding_edge.bin", edge);

        stream = buffered_file_stream_alloc(storage);
        assert(
            buffered_file_stream_open(stream, "/sliding_edge.bin", FSAM_READ, FSOM_OPEN_EXISTING));
        mock_storage_reset_counters(storage);

        size_t p = 0;
        while(p < sz) {
            size_t got = stream_read(stream, buf, 32);
            size_t exp = (sz - p < 32) ? (sz - p) : 32;
            assert(got == exp);
            assert(memcmp(buf, edge + p, got) == 0);
            size_t step = (got < 5) ? got : 5;
            int32_t rev = -((int32_t)(got - step));
            if(rev != 0) assert(stream_seek(stream, rev, StreamOffsetFromCurrent));
            p += step;
        }
        assert(storage->counters.seek_calls == 0);
        assert(stream_read(stream, buf, 32) == 0);
        assert(stream_eof(stream));

        const int32_t back = (sz >= 32) ? 32 : (int32_t)sz;
        mock_storage_reset_counters(storage);
        assert(stream_seek(stream, -back, StreamOffsetFromCurrent));
        assert(!stream_eof(stream));
        assert(stream_read(stream, buf, (size_t)back) == (size_t)back);
        assert(memcmp(buf, edge + sz - (size_t)back, (size_t)back) == 0);
        assert(storage->counters.seek_calls == 0);
        assert(storage->counters.read_calls == 0);

        assert(buffered_file_stream_close(stream));
        stream_free(stream);
        free(edge);
    }

    /* 4. Exact 64-byte backward seek after sliding refill hits RAM; 65-byte triggers reload */
    stream = buffered_file_stream_alloc(storage);
    assert(buffered_file_stream_open(stream, "/sliding_4k.bin", FSAM_READ, FSOM_OPEN_EXISTING));
    uint8_t chunk[1040];
    assert(stream_read(stream, chunk, 1025) == 1025); /* triggers sliding refill at 1024; pos=65 */
    mock_storage_reset_counters(storage);
    assert(
        stream_seek(stream, -65, StreamOffsetFromCurrent)); /* lands at cache pos 0 (offset 960) */
    assert(stream_read(stream, buf, 16) == 16);
    assert(memcmp(buf, payload + 960, 16) == 0);
    assert(storage->counters.seek_calls == 0);
    assert(storage->counters.read_calls == 0);

    /* Seek 1 byte before cache window (offset 959) -> falls back to has_backward_target */
    assert(stream_seek(stream, -17, StreamOffsetFromCurrent));
    assert(stream_read(stream, buf, 16) == 16);
    assert(memcmp(buf, payload + 959, 16) == 0);
    assert(storage->counters.seek_calls == 1);
    assert(storage->counters.read_calls == 1);

    assert(buffered_file_stream_close(stream));
    stream_free(stream);

    /* 5. Write and delete_and_insert after sliding read preserve exact offsets */
    mock_storage_seed(storage, "/sliding_rw.bin", payload);
    stream = buffered_file_stream_alloc(storage);
    assert(
        buffered_file_stream_open(stream, "/sliding_rw.bin", FSAM_READ_WRITE, FSOM_OPEN_EXISTING));
    assert(stream_read(stream, chunk, 1040) == 1040);
    assert(stream_seek(stream, -16, StreamOffsetFromCurrent));
    assert(stream_tell(stream) == 1024);
    assert(stream_write(stream, (const uint8_t*)"PATCH123", 8) == 8);
    assert(buffered_file_stream_sync(stream));
    assert(stream_seek(stream, 1020, StreamOffsetFromStart));
    assert(stream_read(stream, buf, 16) == 16);
    assert(memcmp(buf, payload + 1020, 4) == 0);
    assert(memcmp(buf + 4, "PATCH123", 8) == 0);
    assert(memcmp(buf + 12, payload + 1032, 4) == 0);
    assert(buffered_file_stream_close(stream));
    stream_free(stream);

    free(payload);
    mock_storage_free(storage);
    printf("PASS test_stream_cache_sliding_overlap_and_eof\n");
}

static void test_sliding_overlap_benchmarks(void) {
    Storage* storage = mock_storage_alloc();

    /* Benchmark 1: 8,190-byte FlipperFormat hex line (2,730 hex bytes) */
    const size_t hex_count = 2730;
    uint8_t* expected_hex = malloc(hex_count);
    uint8_t* actual_hex = malloc(hex_count);
    FuriString* hex_file =
        furi_string_alloc_set("Filetype: Flipper NFC device\nVersion: 4\nData:");
    for(size_t i = 0; i < hex_count; i++) {
        expected_hex[i] = (uint8_t)((i * 37 + 11) & 0xFF);
        furi_string_cat_printf(hex_file, " %02X", expected_hex[i]);
    }
    furi_string_push_back(hex_file, '\n');
    mock_storage_seed(storage, "/hex_8k.nfc", furi_string_get_cstr(hex_file));

    /* Single-pass read_hex */
    FlipperFormat* ff = flipper_format_file_alloc(storage);
    assert(flipper_format_file_open_existing(ff, "/hex_8k.nfc"));
    mock_storage_reset_counters(storage);
    memset(actual_hex, 0, hex_count);
    assert(flipper_format_read_hex(ff, "Data", actual_hex, hex_count));
    StorageCounters c_hex1 = storage->counters;
    assert(memcmp(actual_hex, expected_hex, hex_count) == 0);
    flipper_format_free(ff);

    printf(
        "Benchmark Hex 8,190B (1-pass): reads=%zu, seeks=%zu, tells=%zu, sizes=%zu, eofs=%zu, total_ipcs=%zu\n",
        c_hex1.read_calls,
        c_hex1.seek_calls,
        c_hex1.tell_calls,
        c_hex1.size_calls,
        c_hex1.eof_calls,
        storage_total_ipcs(&c_hex1));
    fflush(stdout);
    assert(c_hex1.read_calls <= 9);
    assert(c_hex1.seek_calls == 0);
    assert(c_hex1.tell_calls == 0);
    assert(c_hex1.size_calls == 0);
    assert(storage_total_ipcs(&c_hex1) <= 10); /* 9 reads + 1 initial key-search eof check */

    /* Two-pass get_value_count + read_hex (NFC DESFire pattern) */
    ff = flipper_format_file_alloc(storage);
    assert(flipper_format_file_open_existing(ff, "/hex_8k.nfc"));
    mock_storage_reset_counters(storage);
    uint32_t counted = 0;
    assert(flipper_format_get_value_count(ff, "Data", &counted));
    assert(counted == hex_count);
    memset(actual_hex, 0, hex_count);
    assert(flipper_format_read_hex(ff, "Data", actual_hex, hex_count));
    StorageCounters c_hex2 = storage->counters;
    assert(memcmp(actual_hex, expected_hex, hex_count) == 0);
    flipper_format_free(ff);

    printf(
        "Benchmark Hex 8,190B (2-pass): reads=%zu, seeks=%zu, tells=%zu, sizes=%zu, eofs=%zu, total_ipcs=%zu\n",
        c_hex2.read_calls,
        c_hex2.seek_calls,
        c_hex2.tell_calls,
        c_hex2.size_calls,
        c_hex2.eof_calls,
        storage_total_ipcs(&c_hex2));
    assert(c_hex2.read_calls <= 18);

    furi_string_free(hex_file);
    free(expected_hex);
    free(actual_hex);

    /* Benchmark 2: 512-timing Infrared raw payload (two-pass count + read_uint32) */
    const size_t ir_count = 512;
    uint32_t expected_ir[512];
    uint32_t actual_ir[512];
    FuriString* ir_file = furi_string_alloc_set(
        "Filetype: IR signals file\nVersion: 1\nname: Power\ntype: raw\nfrequency: 38000\nduty_cycle: 0.330000\ndata:");
    for(size_t i = 0; i < ir_count; i++) {
        expected_ir[i] = 450U + (uint32_t)((i * 113U) % 4500U);
        furi_string_cat_printf(ir_file, " %lu", (unsigned long)expected_ir[i]);
    }
    furi_string_push_back(ir_file, '\n');
    mock_storage_seed(storage, "/ir_512.ir", furi_string_get_cstr(ir_file));

    ff = flipper_format_file_alloc(storage);
    assert(flipper_format_file_open_existing(ff, "/ir_512.ir"));
    mock_storage_reset_counters(storage);
    uint32_t ir_counted = 0;
    assert(flipper_format_get_value_count(ff, "data", &ir_counted));
    assert(ir_counted == ir_count);
    memset(actual_ir, 0, sizeof(actual_ir));
    assert(flipper_format_read_uint32(ff, "data", actual_ir, ir_count));
    StorageCounters c_ir = storage->counters;
    assert(memcmp(actual_ir, expected_ir, sizeof(expected_ir)) == 0);
    flipper_format_free(ff);

    printf(
        "Benchmark IR 512-timing (2-pass): reads=%zu, seeks=%zu, tells=%zu, sizes=%zu, eofs=%zu, total_ipcs=%zu\n",
        c_ir.read_calls,
        c_ir.seek_calls,
        c_ir.tell_calls,
        c_ir.size_calls,
        c_ir.eof_calls,
        storage_total_ipcs(&c_ir));
    assert(c_ir.read_calls <= 6);
    furi_string_free(ir_file);

    /* Benchmark 3: Bundled mf_classic_dict.nfc (45,110 bytes, 3,217 lines) */
    mock_storage_seed_from_host_file(
        storage,
        "/mf_classic_dict.nfc",
        FLIPWARE_ROOT "/applications/main/nfc/resources/nfc/assets/mf_classic_dict.nfc");

    Stream* dict_stream = buffered_file_stream_alloc(storage);
    assert(buffered_file_stream_open(
        dict_stream, "/mf_classic_dict.nfc", FSAM_READ, FSOM_OPEN_EXISTING));
    mock_storage_reset_counters(storage);

    FuriString* line = furi_string_alloc();
    size_t line_count = 0;
    while(stream_read_line(dict_stream, line)) {
        line_count++;
    }
    StorageCounters c_dict = storage->counters;
    furi_string_free(line);
    assert(buffered_file_stream_close(dict_stream));
    stream_free(dict_stream);

    printf(
        "Benchmark mf_classic_dict.nfc (%zu lines): reads=%zu, seeks=%zu, tells=%zu, sizes=%zu, eofs=%zu, total_ipcs=%zu\n",
        line_count,
        c_dict.read_calls,
        c_dict.seek_calls,
        c_dict.tell_calls,
        c_dict.size_calls,
        c_dict.eof_calls,
        storage_total_ipcs(&c_dict));
    assert(line_count == 3217);
    assert(c_dict.read_calls <= 48);
    assert(c_dict.seek_calls == 0);
    assert(storage_total_ipcs(&c_dict) <= 48);

    mock_storage_free(storage);
    printf("PASS test_sliding_overlap_benchmarks\n");
}

int main(void) {
    test_buffered_append_cases();
    test_subghz_raw_write_and_playback_ipc();
    test_infrared_raw_append_1024_ipc();
    test_flipper_format_multikey_parse_ipc();
    test_buffered_file_stream_open_reuses_clean_cache();
    test_flipper_format_file_crud_and_cursor();
    test_buffered_backward_seek_cache();
    test_manifest_backward_traversal_ipc();
    test_file_stream_tail_fast_path_benchmark();
    test_file_stream_tail_fast_path_regressions();
    test_buffered_file_stream_eof_short_circuit();
    test_emv_transactions_batch_lookup_and_render();
    test_stream_cache_sliding_overlap_and_eof();
    test_sliding_overlap_benchmarks();
    return 0;
}
