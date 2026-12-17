#include <toolbox/tar/tar_archive.h>
#include <toolbox/compress.h>
#include <storage/storage.h>
#include <furi.h>

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_FILES             32
#define MAX_DIRS              16
#define MAX_PATH_LEN          256
#define EXPECTED_BLOCK_SIZE   (10 * 1024)
#define TAR_HEADER_SIZE       512
#define STORAGE_WRITE_MAX_CHK 65535U

typedef struct {
    bool used;
    char path[MAX_PATH_LEN];
    uint8_t* data;
    size_t size;
    size_t cap;
} MemFile;

struct Storage {
    MemFile files[MAX_FILES];
    char dirs[MAX_DIRS][MAX_PATH_LEN];
    size_t dir_count;

    /* Tracking & fault injection */
    size_t write_calls;
    size_t max_write_req;
    bool allow_large_write;
    size_t short_write_limit; /* 0 = disabled, otherwise cap bytes written per call */
};

struct File {
    Storage* storage;
    MemFile* mem;
    size_t pos;
    bool open;
};

static Storage g_storage;

void furi_delay_ms(uint32_t milliseconds) {
    UNUSED(milliseconds);
}

static void mock_storage_reset(void) {
    for(size_t i = 0; i < MAX_FILES; i++) {
        free(g_storage.files[i].data);
    }
    memset(&g_storage, 0, sizeof(g_storage));
}

static MemFile* mock_find_file(Storage* storage, const char* path) {
    for(size_t i = 0; i < MAX_FILES; i++) {
        if(storage->files[i].used && strcmp(storage->files[i].path, path) == 0) {
            return &storage->files[i];
        }
    }
    return NULL;
}

static MemFile* mock_create_file(Storage* storage, const char* path) {
    MemFile* existing = mock_find_file(storage, path);
    if(existing) {
        existing->size = 0;
        return existing;
    }
    for(size_t i = 0; i < MAX_FILES; i++) {
        if(!storage->files[i].used) {
            storage->files[i].used = true;
            strncpy(storage->files[i].path, path, MAX_PATH_LEN - 1);
            storage->files[i].path[MAX_PATH_LEN - 1] = '\0';
            storage->files[i].data = NULL;
            storage->files[i].size = 0;
            storage->files[i].cap = 0;
            return &storage->files[i];
        }
    }
    abort();
}

static void mock_put_file(const char* path, const uint8_t* data, size_t size) {
    MemFile* mf = mock_create_file(&g_storage, path);
    if(size > 0) {
        mf->data = malloc(size);
        assert(mf->data != NULL);
        memcpy(mf->data, data, size);
        mf->size = size;
        mf->cap = size;
    }
}

File* storage_file_alloc(Storage* storage) {
    File* f = malloc(sizeof(File));
    assert(f != NULL);
    f->storage = storage;
    f->mem = NULL;
    f->pos = 0;
    f->open = false;
    return f;
}

void storage_file_free(File* file) {
    if(!file) return;
    storage_file_close(file);
    free(file);
}

bool storage_file_open(
    File* file,
    const char* path,
    FS_AccessMode access_mode,
    FS_OpenMode open_mode) {
    UNUSED(access_mode);
    if(open_mode == FSOM_CREATE_ALWAYS) {
        file->mem = mock_create_file(file->storage, path);
        file->pos = 0;
        file->open = true;
        return true;
    }
    MemFile* mf = mock_find_file(file->storage, path);
    if(!mf) {
        file->open = false;
        return false;
    }
    file->mem = mf;
    file->pos = 0;
    file->open = true;
    return true;
}

bool storage_file_close(File* file) {
    file->open = false;
    file->mem = NULL;
    file->pos = 0;
    return true;
}

bool storage_file_is_open(File* file) {
    return file && file->open;
}

size_t storage_file_read(File* file, void* buff, size_t bytes_to_read) {
    if(!file || !file->open || !file->mem) return 0;
    if(file->pos >= file->mem->size) return 0;
    size_t avail = file->mem->size - file->pos;
    size_t to_copy = bytes_to_read < avail ? bytes_to_read : avail;
    memcpy(buff, file->mem->data + file->pos, to_copy);
    file->pos += to_copy;
    return to_copy;
}

size_t storage_file_write(File* file, const void* buff, size_t bytes_to_write) {
    if(!file || !file->open || !file->mem) return 0;

    file->storage->write_calls++;
    if(bytes_to_write > file->storage->max_write_req) {
        file->storage->max_write_req = bytes_to_write;
    }

    size_t actual = bytes_to_write;
    if(file->storage->short_write_limit > 0 && actual > file->storage->short_write_limit) {
        actual = file->storage->short_write_limit;
    }

    /*
     * Mirror storage_external_api.c chunking: touch buff in up to UINT16_MAX
     * chunks so an invalid huge size_t (e.g. (size_t)-3) immediately triggers
     * ASan heap-buffer-overflow on the caller's readbuf.
     */
    size_t total = 0;
    while(total < actual) {
        size_t chunk = actual - total;
        if(chunk > STORAGE_WRITE_MAX_CHK) {
            chunk = STORAGE_WRITE_MAX_CHK;
        }
        size_t needed = file->pos + chunk;
        if(needed > file->mem->cap) {
            size_t new_cap = file->mem->cap ? file->mem->cap * 2 : 1024;
            while(new_cap < needed) {
                new_cap *= 2;
            }
            uint8_t* grown = realloc(file->mem->data, new_cap);
            assert(grown != NULL);
            file->mem->data = grown;
            file->mem->cap = new_cap;
        }
        memcpy(file->mem->data + file->pos, (const uint8_t*)buff + total, chunk);
        file->pos += chunk;
        if(file->pos > file->mem->size) {
            file->mem->size = file->pos;
        }
        total += chunk;
    }
    return total;
}

bool storage_file_seek(File* file, uint32_t offset, bool from_start) {
    if(!file || !file->open || !file->mem) return false;
    if(from_start) {
        file->pos = offset;
    } else {
        file->pos += offset;
    }
    return true;
}

uint64_t storage_file_tell(File* file) {
    return (file && file->open) ? file->pos : 0;
}

uint64_t storage_file_size(File* file) {
    return (file && file->open && file->mem) ? file->mem->size : 0;
}

bool storage_dir_open(File* file, const char* path) {
    UNUSED(file);
    UNUSED(path);
    return false;
}

bool storage_dir_read(File* file, FileInfo* fileinfo, char* name, uint16_t name_length) {
    UNUSED(file);
    UNUSED(fileinfo);
    UNUSED(name);
    UNUSED(name_length);
    return false;
}

bool file_info_is_dir(const FileInfo* file_info) {
    return file_info && (file_info->flags & FSF_DIRECTORY);
}

bool storage_simply_mkdir(Storage* storage, const char* path) {
    if(storage->dir_count < MAX_DIRS) {
        strncpy(storage->dirs[storage->dir_count], path, MAX_PATH_LEN - 1);
        storage->dirs[storage->dir_count][MAX_PATH_LEN - 1] = '\0';
        storage->dir_count++;
    }
    return true;
}

/* ---- Mock CompressStreamDecoder for .tgz / .ths mid-stream error tests ---- */

struct CompressStreamDecoder {
    const uint8_t* stream_data;
    size_t stream_len;
    size_t pos;
    bool fail_after_header;
};

static struct {
    const uint8_t* data;
    size_t len;
    bool fail_after_header;
} g_mock_compressed;

CompressStreamDecoder* compress_stream_decoder_alloc(
    CompressType type,
    const void* config,
    CompressIoCallback read_cb,
    void* read_context) {
    UNUSED(type);
    UNUSED(config);
    UNUSED(read_cb);
    UNUSED(read_context);
    CompressStreamDecoder* dec = malloc(sizeof(CompressStreamDecoder));
    assert(dec != NULL);
    dec->stream_data = g_mock_compressed.data;
    dec->stream_len = g_mock_compressed.len;
    dec->pos = 0;
    dec->fail_after_header = g_mock_compressed.fail_after_header;
    return dec;
}

void compress_stream_decoder_free(CompressStreamDecoder* instance) {
    free(instance);
}

bool compress_stream_decoder_read(
    CompressStreamDecoder* instance,
    uint8_t* data_out,
    size_t data_out_size) {
    if(instance->fail_after_header && instance->pos >= TAR_HEADER_SIZE) {
        return false;
    }
    if(instance->pos + data_out_size > instance->stream_len) {
        return false;
    }
    memcpy(data_out, instance->stream_data + instance->pos, data_out_size);
    instance->pos += data_out_size;
    return true;
}

bool compress_stream_decoder_seek(CompressStreamDecoder* instance, size_t position) {
    if(position > instance->stream_len) return false;
    instance->pos = position;
    return true;
}

size_t compress_stream_decoder_tell(CompressStreamDecoder* instance) {
    return instance->pos;
}

bool compress_stream_decoder_rewind(CompressStreamDecoder* instance) {
    instance->pos = 0;
    return true;
}

/* ---- USTAR header builder helper ---- */

static void
    build_ustar_header(uint8_t hdr[TAR_HEADER_SIZE], const char* name, size_t size, char type) {
    memset(hdr, 0, TAR_HEADER_SIZE);
    strncpy((char*)hdr + 0, name, 99);
    snprintf((char*)hdr + 100, 8, "%07o", type == '5' ? 0755U : 0644U);
    snprintf((char*)hdr + 108, 8, "%07o", 0U);
    snprintf((char*)hdr + 116, 8, "%07o", 0U);
    snprintf((char*)hdr + 124, 12, "%011zo", size);
    snprintf((char*)hdr + 136, 12, "%011o", 0U);
    memset(hdr + 148, ' ', 8);
    hdr[156] = (uint8_t)type;
    memcpy(hdr + 257, "ustar", 5);
    hdr[262] = '\0';
    hdr[263] = '0';
    hdr[264] = '0';

    unsigned chksum = 0;
    for(size_t i = 0; i < TAR_HEADER_SIZE; i++) {
        chksum += hdr[i];
    }
    snprintf((char*)hdr + 148, 7, "%06o", chksum);
    hdr[154] = '\0';
    hdr[155] = ' ';
}

/* ---- Test cases ---- */

static void test_truncated_ustar_unpack_to(void) {
    mock_storage_reset();

    /* Build 512-byte USTAR header declaring 1024-byte canary.txt, followed by only 16 bytes */
    uint8_t truncated[TAR_HEADER_SIZE + 16];
    build_ustar_header(truncated, "canary.txt", 1024, '0');
    memset(truncated + TAR_HEADER_SIZE, 'A', 16);

    mock_put_file("/ext/trunc.tar", truncated, sizeof(truncated));

    TarArchive* archive = tar_archive_alloc(&g_storage);
    assert(tar_archive_open(archive, "/ext/trunc.tar", TarOpenModeRead));

    bool ok = tar_archive_unpack_to(archive, "/ext/out", NULL);
    assert(!ok);
    assert(g_storage.write_calls == 0);
    assert(g_storage.max_write_req <= EXPECTED_BLOCK_SIZE);

    tar_archive_free(archive);
    printf("PASS: test_truncated_ustar_unpack_to\n");
}

static void test_truncated_ustar_unpack_file(void) {
    mock_storage_reset();

    uint8_t truncated[TAR_HEADER_SIZE + 16];
    build_ustar_header(truncated, "canary.txt", 1024, '0');
    memset(truncated + TAR_HEADER_SIZE, 'B', 16);

    mock_put_file("/ext/trunc.tar", truncated, sizeof(truncated));

    TarArchive* archive = tar_archive_alloc(&g_storage);
    assert(tar_archive_open(archive, "/ext/trunc.tar", TarOpenModeRead));

    bool ok = tar_archive_unpack_file(archive, "canary.txt", "/ext/out/canary.txt");
    assert(!ok);
    assert(g_storage.write_calls == 0);
    assert(g_storage.max_write_req <= EXPECTED_BLOCK_SIZE);

    tar_archive_free(archive);
    printf("PASS: test_truncated_ustar_unpack_file\n");
}

static void test_short_storage_write_fails(void) {
    mock_storage_reset();

    /* Valid tar with 1024-byte file + 1024-byte null trailer */
    const size_t total = TAR_HEADER_SIZE + 1024 + 1024;
    uint8_t* tar_buf = calloc(1, total);
    assert(tar_buf != NULL);
    build_ustar_header(tar_buf, "file.bin", 1024, '0');
    memset(tar_buf + TAR_HEADER_SIZE, 0x5A, 1024);

    mock_put_file("/ext/valid.tar", tar_buf, total);
    free(tar_buf);

    /* Simulate disk full / partial write: only 128 bytes written out of 1024 */
    g_storage.short_write_limit = 128;

    TarArchive* archive = tar_archive_alloc(&g_storage);
    assert(tar_archive_open(archive, "/ext/valid.tar", TarOpenModeRead));

    bool ok = tar_archive_unpack_to(archive, "/ext/out", NULL);
    assert(!ok);
    assert(g_storage.write_calls == 1);
    assert(g_storage.max_write_req == 1024);

    tar_archive_free(archive);
    printf("PASS: test_short_storage_write_fails\n");
}

static void test_zero_byte_file_extraction(void) {
    mock_storage_reset();

    /* Valid tar with a 0-byte regular file + 1024-byte null trailer */
    const size_t total = TAR_HEADER_SIZE + 1024;
    uint8_t* tar_buf = calloc(1, total);
    assert(tar_buf != NULL);
    build_ustar_header(tar_buf, "empty.txt", 0, '0');

    mock_put_file("/ext/empty.tar", tar_buf, total);
    free(tar_buf);

    TarArchive* archive = tar_archive_alloc(&g_storage);
    assert(tar_archive_open(archive, "/ext/empty.tar", TarOpenModeRead));

    bool ok = tar_archive_unpack_to(archive, "/ext/out", NULL);
    assert(ok);
    assert(g_storage.write_calls == 0);

    MemFile* out = mock_find_file(&g_storage, "/ext/out/empty.txt");
    assert(out != NULL);
    assert(out->size == 0);

    tar_archive_free(archive);
    printf("PASS: test_zero_byte_file_extraction\n");
}

static void test_valid_multiblock_extraction(void) {
    mock_storage_reset();

    /* Build a valid tar using tar_archive write API with dir + small file + 25 KiB file */
    const size_t big_size = 25 * 1024 + 137;
    uint8_t* big_data = malloc(big_size);
    assert(big_data != NULL);
    for(size_t i = 0; i < big_size; i++) {
        big_data[i] = (uint8_t)((i * 31 + 7) & 0xFF);
    }
    const uint8_t small_data[] = "hello tar";

    TarArchive* writer = tar_archive_alloc(&g_storage);
    assert(tar_archive_open(writer, "/ext/multi.tar", TarOpenModeWrite));
    assert(tar_archive_dir_add_element(writer, "sub"));
    assert(tar_archive_store_data(writer, "sub/small.txt", small_data, sizeof(small_data) - 1));
    assert(tar_archive_store_data(writer, "sub/big.bin", big_data, (int32_t)big_size));
    assert(tar_archive_finalize(writer));
    tar_archive_free(writer);

    g_storage.write_calls = 0;
    g_storage.max_write_req = 0;

    TarArchive* reader = tar_archive_alloc(&g_storage);
    assert(tar_archive_open(reader, "/ext/multi.tar", TarOpenModeRead));
    bool ok = tar_archive_unpack_to(reader, "/ext/out", NULL);
    assert(ok);
    assert(g_storage.max_write_req == EXPECTED_BLOCK_SIZE);
    tar_archive_free(reader);

    assert(g_storage.dir_count == 1);
    assert(strcmp(g_storage.dirs[0], "/ext/out/sub") == 0);

    MemFile* small_out = mock_find_file(&g_storage, "/ext/out/sub/small.txt");
    assert(small_out != NULL);
    assert(small_out->size == sizeof(small_data) - 1);
    assert(memcmp(small_out->data, small_data, small_out->size) == 0);

    MemFile* big_out = mock_find_file(&g_storage, "/ext/out/sub/big.bin");
    assert(big_out != NULL);
    assert(big_out->size == big_size);
    assert(memcmp(big_out->data, big_data, big_size) == 0);

    free(big_data);
    printf("PASS: test_valid_multiblock_extraction\n");
}

static void test_compressed_stream_midstream_error(void) {
    /* Verify both .tgz (gzip) and .ths (heatshrink) fail cleanly on MTAR_EREADFAIL */
    uint8_t header_only[TAR_HEADER_SIZE];
    build_ustar_header(header_only, "stream.bin", 2048, '0');

    /* 1) Gzip mode */
    mock_storage_reset();
    const uint8_t dummy_gz[16] = {0x1f, 0x8b, 0x08};
    mock_put_file("/ext/bad.tgz", dummy_gz, sizeof(dummy_gz));
    g_mock_compressed.data = header_only;
    g_mock_compressed.len = sizeof(header_only);
    g_mock_compressed.fail_after_header = true;

    TarArchive* gz = tar_archive_alloc(&g_storage);
    assert(tar_archive_open(gz, "/ext/bad.tgz", TarOpenModeReadGzip));
    assert(!tar_archive_unpack_to(gz, "/ext/out", NULL));
    assert(g_storage.write_calls == 0);
    tar_archive_free(gz);

    /* 2) Heatshrink mode (7-byte HSDS header: magic 0x53445348, ver, win, lookahead) */
    mock_storage_reset();
    const uint8_t hs_header[7] = {'H', 'S', 'D', 'S', 0x01, 0x08, 0x04};
    mock_put_file("/ext/bad.ths", hs_header, sizeof(hs_header));
    g_mock_compressed.data = header_only;
    g_mock_compressed.len = sizeof(header_only);
    g_mock_compressed.fail_after_header = true;

    TarArchive* hs = tar_archive_alloc(&g_storage);
    assert(tar_archive_open(hs, "/ext/bad.ths", TarOpenModeReadHeatshrink));
    assert(!tar_archive_unpack_to(hs, "/ext/out", NULL));
    assert(g_storage.write_calls == 0);
    tar_archive_free(hs);

    printf("PASS: test_compressed_stream_midstream_error\n");
}

static void test_large_block_no_uint16_truncation(void) {
    mock_storage_reset();

    /* 70 KiB (> UINT16_MAX = 65535) written in a single tar_archive_store_data call */
    const size_t large_size = 70 * 1024;
    uint8_t* large_data = malloc(large_size);
    assert(large_data != NULL);
    for(size_t i = 0; i < large_size; i++) {
        large_data[i] = (uint8_t)(i & 0xFF);
    }

    TarArchive* writer = tar_archive_alloc(&g_storage);
    assert(tar_archive_open(writer, "/ext/large.tar", TarOpenModeWrite));
    assert(tar_archive_store_data(writer, "large.bin", large_data, (int32_t)large_size));
    assert(tar_archive_finalize(writer));
    tar_archive_free(writer);

    TarArchive* reader = tar_archive_alloc(&g_storage);
    assert(tar_archive_open(reader, "/ext/large.tar", TarOpenModeRead));
    assert(tar_archive_unpack_to(reader, "/ext/out", NULL));
    tar_archive_free(reader);

    MemFile* out = mock_find_file(&g_storage, "/ext/out/large.bin");
    assert(out != NULL);
    assert(out->size == large_size);
    assert(memcmp(out->data, large_data, large_size) == 0);

    free(large_data);
    printf("PASS: test_large_block_no_uint16_truncation\n");
}

int main(void) {
    test_truncated_ustar_unpack_to();
    test_truncated_ustar_unpack_file();
    test_short_storage_write_fails();
    test_zero_byte_file_extraction();
    test_valid_multiblock_extraction();
    test_compressed_stream_midstream_error();
    test_large_block_no_uint16_truncation();
    mock_storage_reset();
    printf("All tar_archive_extract tests passed!\n");
    return 0;
}
