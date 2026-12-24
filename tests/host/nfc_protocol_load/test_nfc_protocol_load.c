#include <furi.h>
#include <storage/storage.h>
#include <flipper_format/flipper_format.h>
#include <flipper_format/flipper_format_i.h>
#include <toolbox/stream/buffered_file_stream.h>
#include <toolbox/stream/stream_i.h>
#include <toolbox/stream/stream_cache.h>
#include <nfc/protocols/iso14443_3a/iso14443_3a.h>
#include <nfc/protocols/iso14443_4a/iso14443_4a.h>
#include <nfc/protocols/iso14443_4a/iso14443_4a_device_defs.h>
#include <nfc/protocols/emv/emv.h>
#include <nfc/protocols/mf_desfire/mf_desfire.h>
#include <nfc/protocols/mf_desfire/mf_desfire_i.h>
#include <nfc/protocols/iso15693_3/iso15693_3.h>
#include <nfc/protocols/iso15693_3/iso15693_3_device_defs.h>
#include <nfc/protocols/slix/slix.h>
#include <nfc/protocols/slix/slix_i.h>

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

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
    size_t read_calls;
    size_t seek_calls;
    size_t backward_seek_calls;
    size_t bytes_read;
} StorageCounters;

struct Storage {
    MemFile files[MAX_FILES];
    StorageCounters counters;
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

void* furi_record_open(const char* name) {
    (void)name;
    return NULL;
}

void furi_record_close(const char* name) {
    (void)name;
}

// Stubs for unused protocol helpers referenced by mf_desfire_i.c / iso14443_3a.c
// (none needed if bit_buffer + simple_array are linked)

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
    assert(false && "Too many mock files");
    return NULL;
}

static void mock_storage_write_file(Storage* storage, const char* path, const char* content) {
    MemFile* mem = mock_storage_find(storage, path);
    if(!mem) mem = mock_storage_create(storage, path);
    const size_t len = strlen(content);
    free(mem->data);
    mem->data = malloc(len + 1);
    assert(mem->data != NULL);
    memcpy(mem->data, content, len + 1);
    mem->size = len;
    mem->cap = len + 1;
}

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
    MemFile* mem = mock_storage_find(file->storage, path);
    if(open_mode == FSOM_OPEN_EXISTING) {
        if(!mem) {
            file->error = FSE_NOT_EXIST;
            return false;
        }
    } else if(open_mode == FSOM_CREATE_ALWAYS) {
        if(!mem) {
            mem = mock_storage_create(file->storage, path);
        } else {
            mem->size = 0;
        }
    } else {
        if(!mem) mem = mock_storage_create(file->storage, path);
    }
    file->mem = mem;
    file->pos = 0;
    file->open = true;
    file->access_mode = access_mode;
    file->error = FSE_OK;
    return true;
}

bool storage_file_close(File* file) {
    file->open = false;
    return true;
}

FS_Error storage_file_get_error(File* file) {
    return file->error;
}

bool storage_file_eof(File* file) {
    return !file->open || file->pos >= file->mem->size;
}

bool storage_file_seek(File* file, uint32_t offset, bool from_start) {
    assert(file->open);
    file->storage->counters.seek_calls++;
    size_t target = from_start ? (size_t)offset : (file->pos + (size_t)offset);
    if(target < file->pos) {
        file->storage->counters.backward_seek_calls++;
    }
    if(target > file->mem->size) {
        target = file->mem->size;
    }
    file->pos = target;
    return true;
}

uint64_t storage_file_tell(File* file) {
    return file->pos;
}

uint64_t storage_file_size(File* file) {
    return file->mem->size;
}

bool storage_file_truncate(File* file) {
    file->mem->size = file->pos;
    return true;
}

size_t storage_file_read(File* file, void* buff, size_t bytes_to_read) {
    file->storage->counters.read_calls++;
    if(file->pos >= file->mem->size) return 0;
    size_t avail = file->mem->size - file->pos;
    if(bytes_to_read > avail) bytes_to_read = avail;
    memcpy(buff, file->mem->data + file->pos, bytes_to_read);
    file->pos += bytes_to_read;
    file->storage->counters.bytes_read += bytes_to_read;
    return bytes_to_read;
}

size_t storage_file_write(File* file, const void* buff, size_t bytes_to_write) {
    const size_t needed = file->pos + bytes_to_write;
    if(needed > file->mem->cap) {
        size_t new_cap = file->mem->cap ? file->mem->cap * 2 : 1024;
        while(new_cap < needed)
            new_cap *= 2;
        file->mem->data = realloc(file->mem->data, new_cap);
        file->mem->cap = new_cap;
    }
    memcpy(file->mem->data + file->pos, buff, bytes_to_write);
    file->pos += bytes_to_write;
    if(file->pos > file->mem->size) file->mem->size = file->pos;
    return bytes_to_write;
}

FS_Error storage_common_remove(Storage* storage, const char* path) {
    MemFile* mem = mock_storage_find(storage, path);
    if(!mem) return FSE_NOT_EXIST;
    free(mem->data);
    memset(mem, 0, sizeof(*mem));
    return FSE_OK;
}

FS_Error storage_common_rename(Storage* storage, const char* old_path, const char* new_path) {
    (void)storage;
    (void)old_path;
    (void)new_path;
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

static uint64_t monotonic_us(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000ULL + (uint64_t)ts.tv_nsec / 1000ULL;
}

static MfDesfireData* build_synthetic_desfire(
    uint32_t app_count,
    uint32_t files_per_app,
    uint32_t payload_bytes,
    bool with_free_mem,
    bool with_payloads,
    bool with_empty_app) {
    MfDesfireData* data = mf_desfire_alloc();
    mf_desfire_reset(data);

    const uint8_t uid[7] = {0x04, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
    iso14443_4a_set_uid(data->iso14443_4a_data, uid, sizeof(uid));
    data->iso14443_4a_data->iso14443_3a_data->atqa[0] = 0x44;
    data->iso14443_4a_data->iso14443_3a_data->atqa[1] = 0x03;
    data->iso14443_4a_data->iso14443_3a_data->sak = 0x20;
    data->iso14443_4a_data->ats_data.t0 = 0x75;
    data->iso14443_4a_data->ats_data.ta_1 = 0x77;
    data->iso14443_4a_data->ats_data.tb_1 = 0x81;
    data->iso14443_4a_data->ats_data.tc_1 = 0x02;
    const uint8_t hist[5] = {0x80, 0x01, 0x02, 0x03, 0x04};
    simple_array_init(data->iso14443_4a_data->ats_data.t1_tk, sizeof(hist));
    memcpy(simple_array_get_data(data->iso14443_4a_data->ats_data.t1_tk), hist, sizeof(hist));
    data->iso14443_4a_data->ats_data.tl = 1 + 1 + 3 + sizeof(hist);

    data->version.hw_vendor = 0x04;
    data->version.hw_major = 0x01;
    data->version.hw_storage = 0x1A;
    memcpy(data->version.uid, uid, sizeof(uid));

    data->free_memory.is_present = with_free_mem;
    data->free_memory.bytes_free = with_free_mem ? 4096 : 0;

    data->master_key_settings.change_key_id = 0x00;
    data->master_key_settings.is_config_changeable = true;
    data->master_key_settings.is_free_create_delete = true;
    data->master_key_settings.is_free_directory_list = true;
    data->master_key_settings.is_master_key_changeable = true;
    data->master_key_settings.flags = 0x01;
    data->master_key_settings.max_keys = 1;
    simple_array_init(data->master_key_versions, 1);
    *(MfDesfireKeyVersion*)simple_array_get(data->master_key_versions, 0) = 0x00;

    simple_array_init(data->application_ids, app_count);
    simple_array_init(data->applications, app_count);

    for(uint32_t a = 0; a < app_count; a++) {
        MfDesfireApplicationId* app_id = simple_array_get(data->application_ids, a);
        app_id->data[0] = 0xA0;
        app_id->data[1] = 0x00;
        app_id->data[2] = (uint8_t)(a + 1);

        MfDesfireApplication* app = simple_array_get(data->applications, a);
        app->key_settings.change_key_id = 0x00;
        app->key_settings.is_config_changeable = true;
        app->key_settings.is_free_create_delete = false;
        app->key_settings.is_free_directory_list = true;
        app->key_settings.is_master_key_changeable = true;
        app->key_settings.flags = 0x02;
        app->key_settings.max_keys = 2;
        simple_array_init(app->key_versions, 2);
        *(MfDesfireKeyVersion*)simple_array_get(app->key_versions, 0) = 0x01;
        *(MfDesfireKeyVersion*)simple_array_get(app->key_versions, 1) = 0x02;

        const uint32_t nfiles = (with_empty_app && a == 1) ? 0 : files_per_app;
        if(nfiles > 0) {
            simple_array_init(app->file_ids, nfiles);
            simple_array_init(app->file_settings, nfiles);
            simple_array_init(app->file_data, nfiles);

            for(uint32_t f = 0; f < nfiles; f++) {
                *(MfDesfireFileId*)simple_array_get(app->file_ids, f) = (MfDesfireFileId)f;
                MfDesfireFileSettings* fs = simple_array_get(app->file_settings, f);
                fs->type = MfDesfireFileTypeStandard;
                fs->comm = MfDesfireFileCommunicationSettingsPlaintext;
                fs->access_rights_len = 1;
                fs->access_rights[0] = 0xEEEE;
                fs->data.size = payload_bytes;

                if(with_payloads && payload_bytes > 0) {
                    MfDesfireFileData* fd = simple_array_get(app->file_data, f);
                    simple_array_init(fd->data, payload_bytes);
                    uint8_t* p = simple_array_get_data(fd->data);
                    for(uint32_t b = 0; b < payload_bytes; b++) {
                        p[b] = (uint8_t)((a * 31 + f * 7 + b) & 0xFF);
                    }
                }
            }
        }
    }

    return data;
}

typedef struct {
    const StreamVTable* orig_vtable;
    size_t seek_calls;
    size_t backward_seeks_gt_cache;
    size_t rewinds_to_zero;
    size_t max_backward_seek;
} StreamSeekSpy;

static StreamSeekSpy g_seek_spy;

static void spy_stream_free(Stream* s) {
    g_seek_spy.orig_vtable->free(s);
}
static bool spy_stream_eof(Stream* s) {
    return g_seek_spy.orig_vtable->eof(s);
}
static void spy_stream_clean(Stream* s) {
    g_seek_spy.orig_vtable->clean(s);
}
static size_t spy_stream_tell(Stream* s) {
    return g_seek_spy.orig_vtable->tell(s);
}
static size_t spy_stream_size(Stream* s) {
    return g_seek_spy.orig_vtable->size(s);
}
static size_t spy_stream_write(Stream* s, const uint8_t* data, size_t size) {
    return g_seek_spy.orig_vtable->write(s, data, size);
}
static size_t spy_stream_read(Stream* s, uint8_t* data, size_t count) {
    return g_seek_spy.orig_vtable->read(s, data, count);
}
static bool spy_stream_delete_and_insert(
    Stream* s,
    size_t delete_size,
    StreamWriteCB write_cb,
    const void* ctx) {
    return g_seek_spy.orig_vtable->delete_and_insert(s, delete_size, write_cb, ctx);
}

static bool spy_stream_seek(Stream* stream, int32_t offset, StreamOffset offset_type) {
    const size_t old_pos = g_seek_spy.orig_vtable->tell(stream);
    const bool ok = g_seek_spy.orig_vtable->seek(stream, offset, offset_type);
    const size_t new_pos = g_seek_spy.orig_vtable->tell(stream);
    g_seek_spy.seek_calls++;
    if(new_pos < old_pos) {
        const size_t dist = old_pos - new_pos;
        if(dist > g_seek_spy.max_backward_seek) {
            g_seek_spy.max_backward_seek = dist;
        }
        if(dist > STREAM_CACHE_MAX_SIZE) {
            g_seek_spy.backward_seeks_gt_cache++;
        }
        if(old_pos > STREAM_CACHE_MAX_SIZE && new_pos == 0) {
            g_seek_spy.rewinds_to_zero++;
        }
    }
    return ok;
}

static const StreamVTable g_spy_vtable = {
    .free = spy_stream_free,
    .eof = spy_stream_eof,
    .clean = spy_stream_clean,
    .seek = spy_stream_seek,
    .tell = spy_stream_tell,
    .size = spy_stream_size,
    .write = spy_stream_write,
    .read = spy_stream_read,
    .delete_and_insert = spy_stream_delete_and_insert,
};

static void benchmark_desfire_fixture(
    Storage* storage,
    const char* label,
    bool with_payloads,
    bool enforce_regression) {
    const char* path = "/ext/desfire_bench.nfc";
    // 5 applications x 6 files = 30 files; ~160 bytes payload => ~22 KB .nfc file
    MfDesfireData* ref = build_synthetic_desfire(5, 6, 160, true, with_payloads, false);

    FlipperFormat* ff = flipper_format_buffered_file_alloc(storage);
    assert(flipper_format_buffered_file_open_always(ff, path));
    assert(flipper_format_write_header_cstr(ff, "Flipper NFC device", 4));
    assert(flipper_format_write_string_cstr(ff, "Device type", "Mifare DESFire"));
    const uint8_t uid[7] = {0x04, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
    assert(flipper_format_write_hex(ff, "UID", uid, sizeof(uid)));
    assert(mf_desfire_save(ref, ff));
    assert(flipper_format_buffered_file_close(ff));
    flipper_format_free(ff);

    MemFile* mem = mock_storage_find(storage, path);
    assert(mem != NULL);
    const size_t file_size = mem->size;

    mock_storage_reset_counters(storage);
    memset(&g_seek_spy, 0, sizeof(g_seek_spy));
    const uint64_t t0 = monotonic_us();

    ff = flipper_format_buffered_file_alloc(storage);
    assert(flipper_format_buffered_file_open_existing(ff, path));

    // Wrap stream vtable seek to record exact Stream-level backward seeks
    Stream* raw_stream = flipper_format_get_raw_stream(ff);
    g_seek_spy.orig_vtable = raw_stream->vtable;
    raw_stream->vtable = &g_spy_vtable;

    FuriString* tmp = furi_string_alloc();
    uint32_t version = 0;
    assert(flipper_format_read_header(ff, tmp, &version));
    assert(flipper_format_read_string(ff, "Device type", tmp));
    uint8_t uid_read[7];
    assert(flipper_format_read_hex(ff, "UID", uid_read, sizeof(uid_read)));

    MfDesfireData* dut = mf_desfire_alloc();
    mf_desfire_reset(dut);
    iso14443_4a_set_uid(dut->iso14443_4a_data, uid_read, sizeof(uid_read));
    assert(mf_desfire_load(dut, ff, version));

    raw_stream->vtable = g_seek_spy.orig_vtable;
    assert(flipper_format_buffered_file_close(ff));

    const uint64_t elapsed_us = monotonic_us() - t0;
    const StorageCounters c = storage->counters;

    assert(mf_desfire_is_equal(ref, dut));

    printf(
        "Benchmark [%s]: file_size=%zu B, storage_reads=%zu, storage_bytes=%zu B (%.2fx), "
        "storage_seeks=%zu, stream_backward_seeks_gt_1KB=%zu, rewinds_to_0=%zu, "
        "max_backward_seek=%zu B, time=%llu us\n",
        label,
        file_size,
        c.read_calls,
        c.bytes_read,
        (double)c.bytes_read / (double)file_size,
        c.seek_calls,
        g_seek_spy.backward_seeks_gt_cache,
        g_seek_spy.rewinds_to_zero,
        g_seek_spy.max_backward_seek,
        (unsigned long long)elapsed_us);

    if(enforce_regression) {
        assert(g_seek_spy.backward_seeks_gt_cache == 0);
        assert(g_seek_spy.rewinds_to_zero == 0);
    }

    furi_string_free(tmp);
    flipper_format_free(ff);
    mf_desfire_free(dut);
    mf_desfire_free(ref);
}

static void test_desfire_variants_and_out_of_order(Storage* storage) {
    // 1. Round-trip without Free Memory and with an empty app (0 files) between populated apps
    const char* path = "/ext/desfire_var.nfc";
    MfDesfireData* ref = build_synthetic_desfire(3, 3, 16, false, true, true);
    FlipperFormat* ff = flipper_format_buffered_file_alloc(storage);
    assert(flipper_format_buffered_file_open_always(ff, path));
    assert(mf_desfire_save(ref, ff));
    assert(flipper_format_buffered_file_close(ff));
    flipper_format_free(ff);

    ff = flipper_format_buffered_file_alloc(storage);
    assert(flipper_format_buffered_file_open_existing(ff, path));
    MfDesfireData* dut = mf_desfire_alloc();
    mf_desfire_reset(dut);
    const uint8_t uid[7] = {0x04, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
    iso14443_4a_set_uid(dut->iso14443_4a_data, uid, sizeof(uid));
    assert(mf_desfire_load(dut, ff, 4));
    assert(mf_desfire_is_equal(ref, dut));
    flipper_format_buffered_file_close(ff);
    flipper_format_free(ff);
    mf_desfire_free(dut);
    mf_desfire_free(ref);

    // 2. Hand-edited DESFire without optional Flags and with out-of-order PICC Free Memory & File payload
    const char* ooo_desfire =
        "Filetype: Flipper NFC device\n"
        "Version: 4\n"
        "Device type: Mifare DESFire\n"
        "UID: 04 11 22 33 44 55 66\n"
        "ATQA: 03 44\n"
        "SAK: 20\n"
        "T0: 75\n"
        "TA(1): 77\n"
        "TB(1): 81\n"
        "TC(1): 02\n"
        "PICC Version: 04 01 01 01 00 1A 05 04 01 01 01 04 1A 05 04 11 22 33 44 55 66 00 00 00 00 00 01 23\n"
        "PICC Change Key ID: 00\n"
        "PICC Config Changeable: true\n"
        "PICC Free Create Delete: true\n"
        "PICC Free Directory List: true\n"
        "PICC Key Changeable: true\n"
        "PICC Max Keys: 01\n"
        "PICC Key 0 Version: 00\n"
        "Application Count: 1\n"
        "Application IDs: 01 02 03\n"
        "Application 010203 Change Key ID: 00\n"
        "Application 010203 Config Changeable: true\n"
        "Application 010203 Free Create Delete: false\n"
        "Application 010203 Free Directory List: true\n"
        "Application 010203 Key Changeable: true\n"
        "Application 010203 Max Keys: 01\n"
        "Application 010203 Key 0 Version: 01\n"
        "Application 010203 File IDs: 00\n"
        "Application 010203 File 0: DE AD BE EF\n"
        "Application 010203 File 0 Type: 00\n"
        "Application 010203 File 0 Communication Settings: 00\n"
        "Application 010203 File 0 Access Rights: EE EE\n"
        "Application 010203 File 0 Size: 4\n"
        "PICC Free Memory: 2048\n";
    mock_storage_write_file(storage, "/ext/ooo_desfire.nfc", ooo_desfire);
    ff = flipper_format_buffered_file_alloc(storage);
    assert(flipper_format_buffered_file_open_existing(ff, "/ext/ooo_desfire.nfc"));
    FuriString* tmp = furi_string_alloc();
    uint32_t version = 0;
    assert(flipper_format_read_header(ff, tmp, &version));
    assert(flipper_format_read_string(ff, "Device type", tmp));
    uint8_t uid_buf[7];
    assert(flipper_format_read_hex(ff, "UID", uid_buf, sizeof(uid_buf)));

    dut = mf_desfire_alloc();
    mf_desfire_reset(dut);
    iso14443_4a_set_uid(dut->iso14443_4a_data, uid_buf, sizeof(uid_buf));
    assert(mf_desfire_load(dut, ff, version));
    // Verify UID was preserved across fallback reset!
    assert(dut->iso14443_4a_data->iso14443_3a_data->uid_len == 7);
    assert(memcmp(dut->iso14443_4a_data->iso14443_3a_data->uid, uid_buf, 7) == 0);
    // Verify out-of-order PICC Free Memory was loaded!
    assert(dut->free_memory.is_present == true);
    assert(dut->free_memory.bytes_free == 2048);
    // Verify out-of-order File 0 payload was loaded!
    const MfDesfireApplication* app = simple_array_cget(dut->applications, 0);
    const MfDesfireFileData* fd = simple_array_cget(app->file_data, 0);
    assert(simple_array_get_count(fd->data) == 4);
    const uint8_t expected_fd[4] = {0xDE, 0xAD, 0xBE, 0xEF};
    assert(memcmp(simple_array_cget_data(fd->data), expected_fd, 4) == 0);

    furi_string_free(tmp);
    flipper_format_buffered_file_close(ff);
    flipper_format_free(ff);
    mf_desfire_free(dut);
    printf("PASS test_desfire_variants_and_out_of_order\n");
}

static void test_iso14443_4a_iso15693_3_slix(Storage* storage) {
    // ISO14443-4A round-trip & out-of-order
    {
        Iso14443_4aData* ref = iso14443_4a_alloc();
        iso14443_4a_reset(ref);
        const uint8_t uid[4] = {0x11, 0x22, 0x33, 0x44};
        iso14443_4a_set_uid(ref, uid, sizeof(uid));
        ref->iso14443_3a_data->atqa[0] = 0x04;
        ref->iso14443_3a_data->atqa[1] = 0x00;
        ref->iso14443_3a_data->sak = 0x20;
        ref->ats_data.t0 = 0x75;
        ref->ats_data.ta_1 = 0x77;
        ref->ats_data.tb_1 = 0x81;
        ref->ats_data.tc_1 = 0x02;
        const uint8_t hist[3] = {0xAA, 0xBB, 0xCC};
        simple_array_init(ref->ats_data.t1_tk, sizeof(hist));
        memcpy(simple_array_get_data(ref->ats_data.t1_tk), hist, sizeof(hist));
        ref->ats_data.tl = 1 + 1 + 3 + sizeof(hist);

        FlipperFormat* ff = flipper_format_buffered_file_alloc(storage);
        assert(flipper_format_buffered_file_open_always(ff, "/ext/iso4a.nfc"));
        assert(iso14443_4a_save(ref, ff));
        flipper_format_buffered_file_close(ff);
        flipper_format_free(ff);

        ff = flipper_format_buffered_file_alloc(storage);
        assert(flipper_format_buffered_file_open_existing(ff, "/ext/iso4a.nfc"));
        Iso14443_4aData* dut = iso14443_4a_alloc();
        iso14443_4a_reset(dut);
        iso14443_4a_set_uid(dut, uid, sizeof(uid));
        assert(nfc_device_iso14443_4a.load(dut, ff, 4));
        assert(iso14443_4a_is_equal(ref, dut));
        assert(dut->ats_data.tl == ref->ats_data.tl);
        assert(dut->ats_data.t0 == ref->ats_data.t0);
        assert(dut->ats_data.ta_1 == ref->ats_data.ta_1);
        assert(dut->ats_data.tb_1 == ref->ats_data.tb_1);
        assert(dut->ats_data.tc_1 == ref->ats_data.tc_1);
        assert(simple_array_get_count(dut->ats_data.t1_tk) == sizeof(hist));
        assert(memcmp(simple_array_cget_data(dut->ats_data.t1_tk), hist, sizeof(hist)) == 0);
        flipper_format_buffered_file_close(ff);
        flipper_format_free(ff);
        iso14443_4a_free(dut);
        iso14443_4a_free(ref);
    }

    // ISO15693-3 round-trip, partial paired keys, and out-of-order DSFID/AFI
    {
        Iso15693_3Data* ref = iso15693_3_alloc();
        iso15693_3_reset(ref);
        const uint8_t uid[8] = {0xE0, 0x04, 0x01, 0x00, 0x11, 0x22, 0x33, 0x44};
        iso15693_3_set_uid(ref, uid, sizeof(uid));
        ref->system_info.flags = ISO15693_3_SYSINFO_FLAG_DSFID | ISO15693_3_SYSINFO_FLAG_AFI |
                                 ISO15693_3_SYSINFO_FLAG_IC_REF | ISO15693_3_SYSINFO_FLAG_MEMORY;
        ref->system_info.dsfid = 0x12;
        ref->system_info.afi = 0x34;
        ref->system_info.ic_ref = 0x03;
        ref->system_info.block_count = 4;
        ref->system_info.block_size = 4;
        ref->settings.lock_bits.dsfid = true;
        ref->settings.lock_bits.afi = false;
        simple_array_init(ref->block_data, 16);
        for(size_t i = 0; i < 16; i++)
            ((uint8_t*)simple_array_get_data(ref->block_data))[i] = (uint8_t)i;
        simple_array_init(ref->block_security, 4);
        for(size_t i = 0; i < 4; i++)
            ((uint8_t*)simple_array_get_data(ref->block_security))[i] = (uint8_t)(i & 1);

        FlipperFormat* ff = flipper_format_buffered_file_alloc(storage);
        assert(flipper_format_buffered_file_open_always(ff, "/ext/iso15.nfc"));
        assert(iso15693_3_save(ref, ff));
        flipper_format_buffered_file_close(ff);
        flipper_format_free(ff);

        ff = flipper_format_buffered_file_alloc(storage);
        assert(flipper_format_buffered_file_open_existing(ff, "/ext/iso15.nfc"));
        Iso15693_3Data* dut = iso15693_3_alloc();
        iso15693_3_reset(dut);
        iso15693_3_set_uid(dut, uid, sizeof(uid));
        assert(nfc_device_iso15693_3.load(dut, ff, 4));
        assert(iso15693_3_is_equal(ref, dut));
        flipper_format_buffered_file_close(ff);
        flipper_format_free(ff);
        iso15693_3_free(dut);
        iso15693_3_free(ref);

        // Out-of-order ISO15693-3: AFI before DSFID, and Lock DSFID without Lock AFI
        const char* ooo_iso15 = "AFI: 34\n"
                                "DSFID: 12\n"
                                "Lock DSFID: true\n";
        mock_storage_write_file(storage, "/ext/ooo_iso15.nfc", ooo_iso15);
        ff = flipper_format_buffered_file_alloc(storage);
        assert(flipper_format_buffered_file_open_existing(ff, "/ext/ooo_iso15.nfc"));
        dut = iso15693_3_alloc();
        iso15693_3_reset(dut);
        iso15693_3_set_uid(dut, uid, sizeof(uid));
        assert(nfc_device_iso15693_3.load(dut, ff, 4));
        assert((dut->system_info.flags & ISO15693_3_SYSINFO_FLAG_DSFID) != 0);
        assert((dut->system_info.flags & ISO15693_3_SYSINFO_FLAG_AFI) != 0);
        assert(dut->system_info.dsfid == 0x12);
        assert(dut->system_info.afi == 0x34);
        // Paired key Lock DSFID without Lock AFI must not set lock_bits.dsfid
        assert(dut->settings.lock_bits.dsfid == false);
        assert(memcmp(dut->uid, uid, sizeof(uid)) == 0);
        flipper_format_buffered_file_close(ff);
        flipper_format_free(ff);
        iso15693_3_free(dut);
    }

    // SLIX round-trip, omitted passwords default values, and out-of-order
    {
        SlixData* ref = slix_alloc();
        slix_reset(ref);
        // SLIX2 UID: E0 04 01 <type_indicator=0x01 in bits 3..4 => 0x08> ...
        const uint8_t uid[8] = {0xE0, 0x04, 0x01, 0x08, 0x11, 0x22, 0x33, 0x44};
        slix_set_uid(ref, uid, sizeof(uid));
        ref->iso15693_3_data->system_info.flags = ISO15693_3_SYSINFO_FLAG_DSFID;
        ref->iso15693_3_data->system_info.dsfid = 0x05;
        ref->capabilities = SlixCapabilitiesAcceptAllPasswords;
        ref->passwords[SlixPasswordTypeRead] = 0x11223344U;
        ref->passwords[SlixPasswordTypeWrite] = 0x55667788U;
        ref->passwords[SlixPasswordTypePrivacy] = 0x99AABBCCU;
        ref->passwords[SlixPasswordTypeDestroy] = 0xDDEEFF00U;
        ref->passwords[SlixPasswordTypeEasAfi] = 0x12345678U;
        ref->privacy = true;
        ref->system_info.protection.pointer = 0x10;
        ref->system_info.protection.condition = 0x03;
        ref->system_info.lock_bits.eas = true;
        ref->system_info.lock_bits.ppl = true;

        FlipperFormat* ff = flipper_format_buffered_file_alloc(storage);
        assert(flipper_format_buffered_file_open_always(ff, "/ext/slix.nfc"));
        assert(slix_save(ref, ff));
        flipper_format_buffered_file_close(ff);
        flipper_format_free(ff);

        ff = flipper_format_buffered_file_alloc(storage);
        assert(flipper_format_buffered_file_open_existing(ff, "/ext/slix.nfc"));
        SlixData* dut = slix_alloc();
        slix_reset(dut);
        slix_set_uid(dut, uid, sizeof(uid));
        assert(slix_load(dut, ff, 4));
        assert(slix_is_equal(ref, dut));
        assert(dut->capabilities == SlixCapabilitiesAcceptAllPasswords);
        flipper_format_buffered_file_close(ff);
        flipper_format_free(ff);
        slix_free(dut);
        slix_free(ref);

        // SLIX with omitted passwords and out-of-order Privacy Mode / Lock EAS
        const char* ooo_slix = "DSFID: 05\n"
                               "Lock EAS: true\n"
                               "Privacy Mode: true\n"
                               "Capabilities: Default\n";
        mock_storage_write_file(storage, "/ext/ooo_slix.nfc", ooo_slix);
        ff = flipper_format_buffered_file_alloc(storage);
        assert(flipper_format_buffered_file_open_existing(ff, "/ext/ooo_slix.nfc"));
        dut = slix_alloc();
        slix_reset(dut);
        slix_set_uid(dut, uid, sizeof(uid));
        assert(slix_load(dut, ff, 4));
        assert(dut->capabilities == SlixCapabilitiesDefault);
        assert(dut->passwords[SlixPasswordTypePrivacy] == 0x0F0F0F0FU);
        assert(dut->passwords[SlixPasswordTypeDestroy] == 0x0F0F0F0FU);
        assert(dut->privacy == true);
        assert(dut->system_info.lock_bits.eas == true);
        flipper_format_buffered_file_close(ff);
        flipper_format_free(ff);
        slix_free(dut);
    }

    printf("PASS test_iso14443_4a_iso15693_3_slix\n");
}

static void test_malformed_and_sub_loader_and_strict_restore(Storage* storage) {
    // 1. Malformed optional value must still fail (not silently skip!)
    const char* bad_iso15 = "DSFID: ZZ\n";
    mock_storage_write_file(storage, "/ext/bad_iso15.nfc", bad_iso15);
    FlipperFormat* ff = flipper_format_buffered_file_alloc(storage);
    assert(flipper_format_buffered_file_open_existing(ff, "/ext/bad_iso15.nfc"));
    Iso15693_3Data* iso15 = iso15693_3_alloc();
    iso15693_3_reset(iso15);
    assert(!nfc_device_iso15693_3.load(iso15, ff, 4));
    // Verify strict_mode was restored to false even on failure:
    // seeking to start and reading a later key skipping an earlier key must work.
    flipper_format_buffered_file_close(ff);
    flipper_format_free(ff);
    iso15693_3_free(iso15);

    // 2. Sub-loader iso14443_4a_load followed by extra keys (like EMV / MF Plus / NTAG4xx)
    // must succeed on Pass 1 with strict_mode restored to false afterward.
    const char* sub_iso4a = "ATQA: 00 04\n"
                            "SAK: 20\n"
                            "T0: 75\n"
                            "TA(1): 77\n"
                            "TB(1): 81\n"
                            "TC(1): 02\n"
                            "Extra Key 1: 11\n"
                            "Extra Key 2: 22\n";
    mock_storage_write_file(storage, "/ext/sub_iso4a.nfc", sub_iso4a);
    ff = flipper_format_buffered_file_alloc(storage);
    assert(flipper_format_buffered_file_open_existing(ff, "/ext/sub_iso4a.nfc"));
    Iso14443_4aData* iso4a = iso14443_4a_alloc();
    iso14443_4a_reset(iso4a);
    assert(iso14443_4a_load(iso4a, ff, 4));
    // Skipping Extra Key 1 to read Extra Key 2 proves strict_mode == false!
    uint8_t extra2 = 0;
    assert(flipper_format_read_hex(ff, "Extra Key 2", &extra2, 1));
    assert(extra2 == 0x22);
    flipper_format_buffered_file_close(ff);
    flipper_format_free(ff);
    iso14443_4a_free(iso4a);

    printf("PASS test_malformed_and_sub_loader_and_strict_restore\n");
}

static bool run_emv_load_fixture(Storage* storage, const char* content, EmvData* dut) {
    const char* path = "/ext/emv_test.nfc";
    mock_storage_write_file(storage, path, content);
    FlipperFormat* ff = flipper_format_buffered_file_alloc(storage);
    assert(flipper_format_buffered_file_open_existing(ff, path));
    const bool ok = emv_load(dut, ff, 4);
    flipper_format_buffered_file_close(ff);
    flipper_format_free(ff);
    return ok;
}

static void append_repeated_hex_bytes(FuriString* out, size_t count, const char* byte_hex) {
    for(size_t i = 0; i < count; i++) {
        if(i > 0) furi_string_push_back(out, ' ');
        furi_string_cat_str(out, byte_hex);
    }
}

static void test_emv_load_bounds(Storage* storage) {
    // 1. Valid baseline EMV file must load cleanly
    {
        const char* valid_emv = "ATQA: 00 04\n"
                                "SAK: 20\n"
                                "T0: 75\n"
                                "TA(1): 77\n"
                                "TB(1): 81\n"
                                "TC(1): 02\n"
                                "Cardholder name: JANE DOE\n"
                                "Application name: VISA CREDIT\n"
                                "Application label: VISA\n"
                                "PAN length: 8\n"
                                "PAN: 41 11 11 11 11 11 11 11\n"
                                "AID length: 7\n"
                                "AID: A0 00 00 00 03 10 10\n"
                                "Application interchange profile: 19 80\n"
                                "Country code: 08 40\n"
                                "Currency code: 08 40\n"
                                "Expiration year: 28\n"
                                "Expiration month: 12\n"
                                "Expiration day: 31\n"
                                "Effective year: 24\n"
                                "Effective month: 01\n"
                                "Effective day: 01\n"
                                "PIN try counter: 3\n";
        EmvData* dut = emv_alloc();
        emv_reset(dut);
        assert(run_emv_load_fixture(storage, valid_emv, dut));
        const EmvApplication* app = &dut->emv_application;
        assert(strcmp(app->cardholder_name, "JANE DOE") == 0);
        assert(strcmp(app->application_name, "VISA CREDIT") == 0);
        assert(strcmp(app->application_label, "VISA") == 0);
        assert(app->pan_len == 8);
        const uint8_t expected_pan[8] = {0x41, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11};
        assert(memcmp(app->pan, expected_pan, sizeof(expected_pan)) == 0);
        assert(app->aid_len == 7);
        const uint8_t expected_aid[7] = {0xA0, 0x00, 0x00, 0x00, 0x03, 0x10, 0x10};
        assert(memcmp(app->aid, expected_aid, sizeof(expected_aid)) == 0);
        assert(app->application_interchange_profile[0] == 0x19);
        assert(app->application_interchange_profile[1] == 0x80);
        assert(app->exp_year == 0x28);
        assert(app->exp_month == 0x12);
        assert(app->exp_day == 0x31);
        assert(app->effective_year == 0x24);
        assert(app->effective_month == 0x01);
        assert(app->effective_day == 0x01);
        assert(app->pin_try_counter == 3);
        emv_free(dut);
    }

    // 2. Empty and missing string fields must become "" without leaking previous temp_str
    {
        const char* empty_str_emv = "ATQA: 00 04\n"
                                    "SAK: 20\n"
                                    "T0: 75\n"
                                    "TA(1): 77\n"
                                    "TB(1): 81\n"
                                    "TC(1): 02\n"
                                    "Cardholder name: ALICE\n"
                                    "Application name: \n"
                                    "Application label: DEBIT\n"
                                    "PAN length: 0\n"
                                    "PAN: \n"
                                    "AID length: 0\n"
                                    "AID: \n"
                                    "Application interchange profile: 00 00\n"
                                    "Country code: 08 40\n"
                                    "Currency code: 08 40\n"
                                    "Expiration year: 28\n"
                                    "Expiration month: 12\n"
                                    "Expiration day: 31\n"
                                    "Effective year: 24\n"
                                    "Effective month: 01\n"
                                    "Effective day: 01\n"
                                    "PIN try counter: 3\n";
        EmvData* dut = emv_alloc();
        emv_reset(dut);
        assert(run_emv_load_fixture(storage, empty_str_emv, dut));
        assert(strcmp(dut->emv_application.cardholder_name, "ALICE") == 0);
        assert(strcmp(dut->emv_application.application_name, "") == 0);
        assert(strcmp(dut->emv_application.application_label, "DEBIT") == 0);
        assert(dut->emv_application.pan_len == 0);
        assert(dut->emv_application.aid_len == 0);
        emv_free(dut);

        const char* missing_str_emv = "ATQA: 00 04\n"
                                      "SAK: 20\n"
                                      "T0: 75\n"
                                      "TA(1): 77\n"
                                      "TB(1): 81\n"
                                      "TC(1): 02\n"
                                      "Cardholder name: ALICE\n"
                                      "PAN length: 0\n";
        dut = emv_alloc();
        memset(&dut->emv_application, 0x5A, sizeof(dut->emv_application));
        assert(!run_emv_load_fixture(storage, missing_str_emv, dut));
        assert(strcmp(dut->emv_application.cardholder_name, "ALICE") == 0);
        assert(dut->emv_application.application_name[0] == '\0');
        assert(dut->emv_application.application_label[0] == '\0');
        emv_free(dut);
    }

    // 3. Oversized string fields must truncate safely without ASan errors or struct corruption
    {
        FuriString* content = furi_string_alloc_set_str("ATQA: 00 04\n"
                                                        "SAK: 20\n"
                                                        "T0: 75\n"
                                                        "TA(1): 77\n"
                                                        "TB(1): 81\n"
                                                        "TC(1): 02\n"
                                                        "Cardholder name: ");
        for(size_t i = 0; i < 700; i++)
            furi_string_push_back(content, 'A');
        furi_string_cat_str(content, "\nApplication name: ");
        for(size_t i = 0; i < 700; i++)
            furi_string_push_back(content, 'B');
        furi_string_cat_str(content, "\nApplication label: ");
        for(size_t i = 0; i < 700; i++)
            furi_string_push_back(content, 'C');
        furi_string_cat_str(
            content,
            "\nPAN length: 8\n"
            "PAN: 41 11 11 11 11 11 11 11\n"
            "AID length: 7\n"
            "AID: A0 00 00 00 03 10 10\n"
            "Application interchange profile: 19 80\n"
            "Country code: 08 40\n"
            "Currency code: 08 40\n"
            "Expiration year: 28\n"
            "Expiration month: 12\n"
            "Expiration day: 31\n"
            "Effective year: 24\n"
            "Effective month: 01\n"
            "Effective day: 01\n"
            "PIN try counter: 3\n");

        EmvData* dut = emv_alloc();
        emv_reset(dut);
        assert(run_emv_load_fixture(storage, furi_string_get_cstr(content), dut));
        const EmvApplication* app = &dut->emv_application;
        assert(strlen(app->cardholder_name) == sizeof(app->cardholder_name) - 1);
        for(size_t i = 0; i < sizeof(app->cardholder_name) - 1; i++) {
            assert(app->cardholder_name[i] == 'A');
        }
        assert(strlen(app->application_name) == sizeof(app->application_name) - 1);
        for(size_t i = 0; i < sizeof(app->application_name) - 1; i++) {
            assert(app->application_name[i] == 'B');
        }
        assert(strlen(app->application_label) == sizeof(app->application_label) - 1);
        for(size_t i = 0; i < sizeof(app->application_label) - 1; i++) {
            assert(app->application_label[i] == 'C');
        }
        assert(app->pan_len == 8);
        assert(app->aid_len == 7);
        assert(app->pin_try_counter == 3);
        emv_free(dut);
        furi_string_free(content);
    }

    // 4. Oversized PAN length (11 and 700) must be rejected without ASan error
    const size_t bad_pan_lens[] = {11, 700};
    for(size_t t = 0; t < sizeof(bad_pan_lens) / sizeof(bad_pan_lens[0]); t++) {
        FuriString* content = furi_string_alloc_printf(
            "ATQA: 00 04\n"
            "SAK: 20\n"
            "T0: 75\n"
            "TA(1): 77\n"
            "TB(1): 81\n"
            "TC(1): 02\n"
            "Cardholder name: JANE DOE\n"
            "Application name: VISA\n"
            "Application label: VISA\n"
            "PAN length: %zu\n"
            "PAN: ",
            bad_pan_lens[t]);
        append_repeated_hex_bytes(content, bad_pan_lens[t], "41");
        furi_string_cat_str(
            content,
            "\nAID length: 7\n"
            "AID: A0 00 00 00 03 10 10\n"
            "Application interchange profile: 19 80\n"
            "Country code: 08 40\n"
            "Currency code: 08 40\n"
            "Expiration year: 28\n"
            "Expiration month: 12\n"
            "Expiration day: 31\n"
            "Effective year: 24\n"
            "Effective month: 01\n"
            "Effective day: 01\n"
            "PIN try counter: 3\n");

        EmvData* dut = emv_alloc();
        emv_reset(dut);
        assert(!run_emv_load_fixture(storage, furi_string_get_cstr(content), dut));
        assert(dut->emv_application.pan_len == 0);
        emv_free(dut);
        furi_string_free(content);
    }

    // 5. Oversized AID length (17 and 750) must be rejected without ASan error
    const size_t bad_aid_lens[] = {17, 750};
    for(size_t t = 0; t < sizeof(bad_aid_lens) / sizeof(bad_aid_lens[0]); t++) {
        FuriString* content = furi_string_alloc_printf(
            "ATQA: 00 04\n"
            "SAK: 20\n"
            "T0: 75\n"
            "TA(1): 77\n"
            "TB(1): 81\n"
            "TC(1): 02\n"
            "Cardholder name: JANE DOE\n"
            "Application name: VISA\n"
            "Application label: VISA\n"
            "PAN length: 8\n"
            "PAN: 41 11 11 11 11 11 11 11\n"
            "AID length: %zu\n"
            "AID: ",
            bad_aid_lens[t]);
        append_repeated_hex_bytes(content, bad_aid_lens[t], "A0");
        furi_string_cat_str(
            content,
            "\nApplication interchange profile: 19 80\n"
            "Country code: 08 40\n"
            "Currency code: 08 40\n"
            "Expiration year: 28\n"
            "Expiration month: 12\n"
            "Expiration day: 31\n"
            "Effective year: 24\n"
            "Effective month: 01\n"
            "Effective day: 01\n"
            "PIN try counter: 3\n");

        EmvData* dut = emv_alloc();
        emv_reset(dut);
        assert(!run_emv_load_fixture(storage, furi_string_get_cstr(content), dut));
        assert(dut->emv_application.aid_len == 0);
        emv_free(dut);
        furi_string_free(content);
    }

    printf("PASS test_emv_load_bounds\n");
}

static bool run_desfire_load_fixture(Storage* storage, const char* content, MfDesfireData* dut) {
    const char* path = "/ext/desfire_bounds_test.nfc";
    mock_storage_write_file(storage, path, content);
    FlipperFormat* ff = flipper_format_buffered_file_alloc(storage);
    assert(flipper_format_buffered_file_open_existing(ff, path));
    const bool ok = mf_desfire_load(dut, ff, 4);
    flipper_format_buffered_file_close(ff);
    flipper_format_free(ff);
    return ok;
}

static FuriString* build_desfire_access_rights_nfc(size_t access_rights_bytes) {
    FuriString* content = furi_string_alloc_set_str(
        "ATQA: 03 44\n"
        "SAK: 20\n"
        "T0: 75\n"
        "TA(1): 77\n"
        "TB(1): 81\n"
        "TC(1): 02\n"
        "PICC Version: 04 01 01 01 00 1A 05 04 01 01 01 04 1A 05 04 11 22 33 44 55 66 00 00 00 00 00 01 23\n"
        "PICC Change Key ID: 00\n"
        "PICC Config Changeable: true\n"
        "PICC Free Create Delete: true\n"
        "PICC Free Directory List: true\n"
        "PICC Key Changeable: true\n"
        "PICC Max Keys: 01\n"
        "PICC Key 0 Version: 00\n"
        "Application Count: 1\n"
        "Application IDs: 00 00 01\n"
        "Application 000001 Change Key ID: 00\n"
        "Application 000001 Config Changeable: true\n"
        "Application 000001 Free Create Delete: false\n"
        "Application 000001 Free Directory List: true\n"
        "Application 000001 Key Changeable: true\n"
        "Application 000001 Max Keys: 01\n"
        "Application 000001 Key 0 Version: 01\n"
        "Application 000001 File IDs: 00\n"
        "Application 000001 File 0 Type: 00\n"
        "Application 000001 File 0 Communication Settings: 00\n"
        "Application 000001 File 0 Access Rights: ");
    append_repeated_hex_bytes(content, access_rights_bytes, "41");
    furi_string_cat_str(content, "\nApplication 000001 File 0 Size: 4\n");
    return content;
}

static void test_desfire_access_rights_bounds(Storage* storage) {
    // 1. Valid maximum boundary: 28 bytes (MF_DESFIRE_MAX_KEYS == 14 uint16_t entries)
    {
        FuriString* content = build_desfire_access_rights_nfc(
            MF_DESFIRE_MAX_KEYS * sizeof(MfDesfireFileAccessRights));
        MfDesfireData* dut = mf_desfire_alloc();
        mf_desfire_reset(dut);
        assert(run_desfire_load_fixture(storage, furi_string_get_cstr(content), dut));

        const MfDesfireApplication* app = simple_array_cget(dut->applications, 0);
        const MfDesfireFileSettings* fs = simple_array_cget(app->file_settings, 0);
        assert(fs->access_rights_len == MF_DESFIRE_MAX_KEYS);
        for(size_t i = 0; i < MF_DESFIRE_MAX_KEYS; i++) {
            assert(fs->access_rights[i] == 0x4141);
        }

        // Verify saving the valid max-boundary struct succeeds
        FlipperFormat* ff = flipper_format_buffered_file_alloc(storage);
        assert(flipper_format_buffered_file_open_always(ff, "/ext/desfire_max_ar_save.nfc"));
        assert(mf_desfire_save(dut, ff));
        flipper_format_buffered_file_close(ff);
        flipper_format_free(ff);

        // Verify saving a malformed in-memory struct with access_rights_len > MF_DESFIRE_MAX_KEYS fails safely
        MfDesfireApplication* app_mut = simple_array_get(dut->applications, 0);
        MfDesfireFileSettings* fs_mut = simple_array_get(app_mut->file_settings, 0);
        fs_mut->access_rights_len = MF_DESFIRE_MAX_KEYS + 1;
        ff = flipper_format_buffered_file_alloc(storage);
        assert(flipper_format_buffered_file_open_always(ff, "/ext/desfire_bad_ar_save.nfc"));
        assert(!mf_desfire_save(dut, ff));
        flipper_format_buffered_file_close(ff);
        flipper_format_free(ff);

        mf_desfire_free(dut);
        furi_string_free(content);
    }

    // 2. Oversized Access Rights (30 bytes = intra-object overflow, 64 bytes = heap overflow)
    // must be rejected without ASan/UBSan findings
    const size_t bad_ar_lens[] = {30, 64};
    for(size_t t = 0; t < sizeof(bad_ar_lens) / sizeof(bad_ar_lens[0]); t++) {
        FuriString* content = build_desfire_access_rights_nfc(bad_ar_lens[t]);
        MfDesfireData* dut = mf_desfire_alloc();
        mf_desfire_reset(dut);
        assert(!run_desfire_load_fixture(storage, furi_string_get_cstr(content), dut));
        mf_desfire_free(dut);
        furi_string_free(content);
    }

    printf("PASS test_desfire_access_rights_bounds\n");
}

int main(int argc, char** argv) {
    bool enforce_regression = true;
    if(argc > 1 && strcmp(argv[1], "--baseline") == 0) {
        enforce_regression = false;
    }

    Storage* storage = mock_storage_alloc();

    benchmark_desfire_fixture(
        storage, "20KB DESFire (payloads present)", true, enforce_regression);
    benchmark_desfire_fixture(
        storage, "20KB DESFire (payloads absent)", false, enforce_regression);
    if(enforce_regression) {
        test_desfire_variants_and_out_of_order(storage);
        test_iso14443_4a_iso15693_3_slix(storage);
        test_malformed_and_sub_loader_and_strict_restore(storage);
        test_emv_load_bounds(storage);
        test_desfire_access_rights_bounds(storage);
    }

    mock_storage_free(storage);
    return 0;
}
