#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <flipper_format/flipper_format.h>
#include <furi.h>
#include <furi_hal.h>
#include <furi_hal_random.h>
#include <storage/storage.h>

#include "crypto/sha256.h"
#include "pin/store/internal.h"
#include "pin/store/state_store.h"
#include "store/bootstrap.h"
#include "zerofido_crypto.h"
#include "zerofido_pin.h"
#include "zerofido_storage.h"

/* ---------------- Minimal in-memory Storage implementation ---------------- */

#define MAX_VFS_FILES 64
#define MAX_VFS_PATH  192
#define MAX_VFS_DATA  1024

typedef struct {
    bool used;
    char path[MAX_VFS_PATH];
    uint8_t data[MAX_VFS_DATA];
    size_t size;
} VfsEntry;

struct Storage {
    VfsEntry files[MAX_VFS_FILES];
    bool fail_int_writes;
    char fail_remove_path[MAX_VFS_PATH];
};

struct File {
    Storage* storage;
    bool open;
    bool is_dir;
    FS_AccessMode access_mode;
    char path[MAX_VFS_PATH];
    size_t pos;
    size_t dir_cursor;
};

static void vfs_reset(Storage* s) {
    memset(s, 0, sizeof(*s));
}

static VfsEntry* vfs_find(Storage* s, const char* path) {
    if(!s || !path) {
        return NULL;
    }
    for(size_t i = 0; i < MAX_VFS_FILES; ++i) {
        if(s->files[i].used && strcmp(s->files[i].path, path) == 0) {
            return &s->files[i];
        }
    }
    return NULL;
}

static VfsEntry* vfs_alloc(Storage* s, const char* path) {
    VfsEntry* existing = vfs_find(s, path);
    if(existing) {
        return existing;
    }
    for(size_t i = 0; i < MAX_VFS_FILES; ++i) {
        if(!s->files[i].used) {
            memset(&s->files[i], 0, sizeof(s->files[i]));
            s->files[i].used = true;
            strncpy(s->files[i].path, path, sizeof(s->files[i].path) - 1U);
            return &s->files[i];
        }
    }
    return NULL;
}

static bool vfs_is_int_path(const char* path) {
    return path &&
           strncmp(path, STORAGE_INT_PATH_PREFIX "/", strlen(STORAGE_INT_PATH_PREFIX "/")) == 0;
}

File* storage_file_alloc(Storage* storage) {
    File* f = calloc(1, sizeof(*f));
    if(f) {
        f->storage = storage;
    }
    return f;
}

void storage_file_free(File* file) {
    free(file);
}

bool storage_file_open(
    File* file,
    const char* path,
    FS_AccessMode access_mode,
    FS_OpenMode open_mode) {
    if(!file || !file->storage || !path) {
        return false;
    }
    if((access_mode & FSAM_WRITE) && file->storage->fail_int_writes && vfs_is_int_path(path)) {
        return false;
    }
    VfsEntry* entry = vfs_find(file->storage, path);
    if(open_mode == FSOM_OPEN_EXISTING) {
        if(!entry) {
            return false;
        }
    } else if(open_mode == FSOM_CREATE_ALWAYS) {
        entry = vfs_alloc(file->storage, path);
        if(!entry) {
            return false;
        }
        entry->size = 0U;
    } else {
        return false;
    }
    file->open = true;
    file->is_dir = false;
    file->access_mode = access_mode;
    file->pos = 0U;
    strncpy(file->path, path, sizeof(file->path) - 1U);
    file->path[sizeof(file->path) - 1U] = '\0';
    return true;
}

bool storage_file_close(File* file) {
    if(!file) {
        return false;
    }
    file->open = false;
    return true;
}

uint64_t storage_file_size(File* file) {
    if(!file || !file->open || !file->storage) {
        return 0U;
    }
    VfsEntry* entry = vfs_find(file->storage, file->path);
    return entry ? entry->size : 0U;
}

size_t storage_file_read(File* file, void* buff, size_t bytes_to_read) {
    if(!file || !file->open || !file->storage || !buff) {
        return 0U;
    }
    VfsEntry* entry = vfs_find(file->storage, file->path);
    if(!entry || file->pos >= entry->size) {
        return 0U;
    }
    size_t avail = entry->size - file->pos;
    size_t n = bytes_to_read < avail ? bytes_to_read : avail;
    memcpy(buff, entry->data + file->pos, n);
    file->pos += n;
    return n;
}

size_t storage_file_write(File* file, const void* buff, size_t bytes_to_write) {
    if(!file || !file->open || !file->storage || !buff) {
        return 0U;
    }
    if(file->storage->fail_int_writes && vfs_is_int_path(file->path)) {
        return 0U;
    }
    VfsEntry* entry = vfs_find(file->storage, file->path);
    if(!entry || file->pos + bytes_to_write > MAX_VFS_DATA) {
        return 0U;
    }
    memcpy(entry->data + file->pos, buff, bytes_to_write);
    file->pos += bytes_to_write;
    if(file->pos > entry->size) {
        entry->size = file->pos;
    }
    return bytes_to_write;
}

bool storage_file_exists(Storage* storage, const char* path) {
    return vfs_find(storage, path) != NULL;
}

bool storage_dir_exists(Storage* storage, const char* path) {
    (void)storage;
    (void)path;
    return true;
}

bool storage_simply_mkdir(Storage* storage, const char* path) {
    (void)storage;
    (void)path;
    return true;
}

bool storage_dir_open(File* file, const char* path) {
    if(!file || !file->storage || !path) {
        return false;
    }
    file->open = true;
    file->is_dir = true;
    file->dir_cursor = 0U;
    strncpy(file->path, path, sizeof(file->path) - 1U);
    file->path[sizeof(file->path) - 1U] = '\0';
    return true;
}

bool storage_dir_read(File* file, FileInfo* fileinfo, char* name, uint16_t name_maxlen) {
    if(!file || !file->open || !file->is_dir || !file->storage || !fileinfo || !name) {
        return false;
    }
    size_t dir_len = strlen(file->path);
    while(file->dir_cursor < MAX_VFS_FILES) {
        VfsEntry* entry = &file->storage->files[file->dir_cursor++];
        if(!entry->used) {
            continue;
        }
        if(strncmp(entry->path, file->path, dir_len) == 0 && entry->path[dir_len] == '/') {
            const char* child = entry->path + dir_len + 1U;
            if(strchr(child, '/') != NULL) {
                continue;
            }
            strncpy(name, child, name_maxlen - 1U);
            name[name_maxlen - 1U] = '\0';
            fileinfo->flags = 0U;
            fileinfo->size = entry->size;
            return true;
        }
    }
    return false;
}

bool storage_dir_close(File* file) {
    if(!file) {
        return false;
    }
    file->open = false;
    return true;
}

FS_Error storage_common_remove(Storage* storage, const char* path) {
    if(!storage || !path) {
        return FSE_INVALID_PARAMETER;
    }
    if(storage->fail_remove_path[0] != '\0' && strcmp(storage->fail_remove_path, path) == 0) {
        return FSE_DENIED;
    }
    VfsEntry* entry = vfs_find(storage, path);
    if(!entry) {
        return FSE_NOT_EXIST;
    }
    memset(entry, 0, sizeof(*entry));
    return FSE_OK;
}

FS_Error storage_common_rename(Storage* storage, const char* old_path, const char* new_path) {
    if(!storage || !old_path || !new_path) {
        return FSE_INVALID_PARAMETER;
    }
    if(storage->fail_int_writes && vfs_is_int_path(new_path)) {
        return FSE_DENIED;
    }
    VfsEntry* src = vfs_find(storage, old_path);
    if(!src) {
        return FSE_NOT_EXIST;
    }
    VfsEntry* dst = vfs_find(storage, new_path);
    if(dst && dst != src) {
        memset(dst, 0, sizeof(*dst));
    }
    strncpy(src->path, new_path, sizeof(src->path) - 1U);
    src->path[sizeof(src->path) - 1U] = '\0';
    return FSE_OK;
}

FS_Error storage_common_copy(Storage* storage, const char* old_path, const char* new_path) {
    if(!storage || !old_path || !new_path) {
        return FSE_INVALID_PARAMETER;
    }
    if(storage->fail_int_writes && vfs_is_int_path(new_path)) {
        return FSE_DENIED;
    }
    VfsEntry* src = vfs_find(storage, old_path);
    if(!src) {
        return FSE_NOT_EXIST;
    }
    VfsEntry* dst = vfs_alloc(storage, new_path);
    if(!dst) {
        return FSE_INTERNAL;
    }
    memcpy(dst->data, src->data, src->size);
    dst->size = src->size;
    return FSE_OK;
}

/* ---------------- Enclave & Crypto stubs backed by ZeroFIDO AES/SHA256 ---------------- */

static const uint8_t g_enclave_key[32] = {
    0x10, 0x21, 0x32, 0x43, 0x54, 0x65, 0x76, 0x87, 0x98, 0xA9, 0xBA, 0xCB, 0xDC, 0xED, 0xFE, 0x0F,
    0x1E, 0x2D, 0x3C, 0x4B, 0x5A, 0x69, 0x78, 0x87, 0x96, 0xA5, 0xB4, 0xC3, 0xD2, 0xE1, 0xF0, 0x01,
};
static bool g_enclave_loaded = false;
static uint8_t g_enclave_iv[16];
static uint32_t g_prng_state = 0xA5A55A5AU;

void furi_hal_random_fill_buf(uint8_t* buf, size_t len) {
    for(size_t i = 0; i < len; ++i) {
        g_prng_state = g_prng_state * 1664525UL + 1013904223UL;
        buf[i] = (uint8_t)(g_prng_state >> 24U);
    }
}

bool furi_hal_crypto_enclave_ensure_key(uint8_t slot) {
    return slot == FURI_HAL_CRYPTO_ENCLAVE_UNIQUE_KEY_SLOT;
}

bool furi_hal_crypto_enclave_load_key(uint8_t slot, const uint8_t* iv) {
    if(slot != FURI_HAL_CRYPTO_ENCLAVE_UNIQUE_KEY_SLOT || !iv || g_enclave_loaded) {
        return false;
    }
    memcpy(g_enclave_iv, iv, sizeof(g_enclave_iv));
    g_enclave_loaded = true;
    return true;
}

bool furi_hal_crypto_enclave_unload_key(uint8_t slot) {
    if(slot != FURI_HAL_CRYPTO_ENCLAVE_UNIQUE_KEY_SLOT || !g_enclave_loaded) {
        return false;
    }
    memset(g_enclave_iv, 0, sizeof(g_enclave_iv));
    g_enclave_loaded = false;
    return true;
}

static void enclave_feistel_round(
    const uint8_t key[32],
    uint8_t round,
    const uint8_t in[8],
    uint8_t out[8]) {
    uint8_t digest[32];
    ZfSha256Context ctx;
    zf_sha256_init(&ctx);
    zf_sha256_update(&ctx, key, 32U);
    zf_sha256_update(&ctx, &round, 1U);
    zf_sha256_update(&ctx, in, 8U);
    zf_sha256_finish(&ctx, digest);
    memcpy(out, digest, 8U);
}

static void enclave_block_encrypt(const uint8_t key[32], const uint8_t in[16], uint8_t out[16]) {
    uint8_t l[8], r[8], f[8], next_r[8];
    memcpy(l, in, 8U);
    memcpy(r, in + 8U, 8U);
    for(uint8_t round = 0; round < 4U; ++round) {
        enclave_feistel_round(key, round, r, f);
        for(size_t i = 0; i < 8U; ++i) {
            next_r[i] = (uint8_t)(l[i] ^ f[i]);
        }
        memcpy(l, r, 8U);
        memcpy(r, next_r, 8U);
    }
    memcpy(out, l, 8U);
    memcpy(out + 8U, r, 8U);
}

static void enclave_block_decrypt(const uint8_t key[32], const uint8_t in[16], uint8_t out[16]) {
    uint8_t l[8], r[8], f[8], prev_l[8];
    memcpy(l, in, 8U);
    memcpy(r, in + 8U, 8U);
    for(int round = 3; round >= 0; --round) {
        enclave_feistel_round(key, (uint8_t)round, l, f);
        for(size_t i = 0; i < 8U; ++i) {
            prev_l[i] = (uint8_t)(r[i] ^ f[i]);
        }
        memcpy(r, l, 8U);
        memcpy(l, prev_l, 8U);
    }
    memcpy(out, l, 8U);
    memcpy(out + 8U, r, 8U);
}

bool furi_hal_crypto_encrypt(const uint8_t* input, uint8_t* output, size_t size) {
    if(!g_enclave_loaded || !input || !output || size == 0U || (size % 16U) != 0U) {
        return false;
    }
    uint8_t prev[16];
    memcpy(prev, g_enclave_iv, 16U);
    for(size_t off = 0; off < size; off += 16U) {
        uint8_t xored[16];
        for(size_t i = 0; i < 16U; ++i) {
            xored[i] = (uint8_t)(input[off + i] ^ prev[i]);
        }
        enclave_block_encrypt(g_enclave_key, xored, output + off);
        memcpy(prev, output + off, 16U);
    }
    return true;
}

bool furi_hal_crypto_decrypt(const uint8_t* input, uint8_t* output, size_t size) {
    if(!g_enclave_loaded || !input || !output || size == 0U || (size % 16U) != 0U) {
        return false;
    }
    uint8_t prev[16];
    memcpy(prev, g_enclave_iv, 16U);
    for(size_t off = 0; off < size; off += 16U) {
        uint8_t dec[16];
        uint8_t ct[16];
        memcpy(ct, input + off, 16U);
        enclave_block_decrypt(g_enclave_key, ct, dec);
        for(size_t i = 0; i < 16U; ++i) {
            output[off + i] = (uint8_t)(dec[i] ^ prev[i]);
        }
        memcpy(prev, ct, 16U);
    }
    return true;
}

/* Minimal ZeroFIDO crypto wrappers used by pin/storage modules */
void zf_crypto_secure_zero(void* data, size_t size) {
    volatile uint8_t* p = (volatile uint8_t*)data;
    while(size--) {
        *p++ = 0U;
    }
}

void zf_crypto_sha256(const uint8_t* data, size_t size, uint8_t out[32]) {
    ZfSha256Context ctx;
    zf_sha256_init(&ctx);
    zf_sha256_update(&ctx, data, size);
    zf_sha256_finish(&ctx, out);
}

void zf_crypto_sha256_concat(
    const uint8_t* first,
    size_t first_size,
    const uint8_t* second,
    size_t second_size,
    uint8_t out[32]) {
    ZfSha256Context ctx;
    zf_sha256_init(&ctx);
    zf_sha256_update(&ctx, first, first_size);
    zf_sha256_update(&ctx, second, second_size);
    zf_sha256_finish(&ctx, out);
}

bool zf_crypto_constant_time_equal(const uint8_t* left, const uint8_t* right, size_t size) {
    uint8_t diff = 0U;
    for(size_t i = 0; i < size; ++i) {
        diff |= (uint8_t)(left[i] ^ right[i]);
    }
    return diff == 0U;
}

bool zf_crypto_generate_key_agreement_key(ZfP256KeyAgreementKey* key) {
    if(!key) {
        return false;
    }
    furi_hal_random_fill_buf(key->private_key, sizeof(key->private_key));
    furi_hal_random_fill_buf(key->public_x, sizeof(key->public_x));
    furi_hal_random_fill_buf(key->public_y, sizeof(key->public_y));
    return true;
}

/* Minimal stubs for unused symbols referenced by zerofido_storage.c / bootstrap.c / pin */
FuriString* furi_string_alloc(void) {
    return NULL;
}
void furi_string_free(FuriString* str) {
    (void)str;
}
const char* furi_string_get_cstr(const FuriString* str) {
    (void)str;
    return "";
}
uint32_t furi_get_tick(void) {
    return 0U;
}
uint32_t furi_ms_to_ticks(uint32_t ms) {
    return ms;
}

FlipperFormat* flipper_format_file_alloc(Storage* storage) {
    (void)storage;
    return NULL;
}
void flipper_format_free(FlipperFormat* ff) {
    (void)ff;
}
bool flipper_format_file_open_always(FlipperFormat* ff, const char* path) {
    (void)ff;
    (void)path;
    return false;
}
bool flipper_format_file_open_existing(FlipperFormat* ff, const char* path) {
    (void)ff;
    (void)path;
    return false;
}
bool flipper_format_file_close(FlipperFormat* ff) {
    (void)ff;
    return false;
}
bool flipper_format_write_header_cstr(FlipperFormat* ff, const char* t, uint32_t v) {
    (void)ff;
    (void)t;
    (void)v;
    return false;
}
bool flipper_format_write_uint32(FlipperFormat* ff, const char* k, const uint32_t* d, uint32_t s) {
    (void)ff;
    (void)k;
    (void)d;
    (void)s;
    return false;
}
bool flipper_format_write_hex(FlipperFormat* ff, const char* k, const uint8_t* d, uint32_t s) {
    (void)ff;
    (void)k;
    (void)d;
    (void)s;
    return false;
}
bool flipper_format_read_header(FlipperFormat* ff, FuriString* t, uint32_t* v) {
    (void)ff;
    (void)t;
    (void)v;
    return false;
}
bool flipper_format_read_uint32(FlipperFormat* ff, const char* k, uint32_t* d, uint32_t s) {
    (void)ff;
    (void)k;
    (void)d;
    (void)s;
    return false;
}
bool flipper_format_read_hex(FlipperFormat* ff, const char* k, uint8_t* d, uint32_t s) {
    (void)ff;
    (void)k;
    (void)d;
    (void)s;
    return false;
}

void zf_pin_refresh_pin_token(uint8_t pin_token[ZF_PIN_TOKEN_LEN]) {
    furi_hal_random_fill_buf(pin_token, ZF_PIN_TOKEN_LEN);
}
void zf_pin_reset_token_metadata(ZfClientPinState* state) {
    state->pin_token_active = false;
    state->pin_token_issued_at = 0U;
    state->pin_token_permissions = 0U;
    state->pin_token_permissions_scoped = false;
    state->pin_token_permissions_managed = false;
    state->pin_token_permissions_rp_id_set = false;
    memset(
        state->pin_token_permissions_rp_id_hash,
        0,
        sizeof(state->pin_token_permissions_rp_id_hash));
}
void zf_pin_invalidate_token_state(ZfClientPinState* state) {
    zf_pin_reset_token_metadata(state);
}

/* Stubs for bootstrap.c index functions not exercised by wipe test */
void zf_store_clear(ZfCredentialStore* store) {
    (void)store;
}
bool zf_store_ensure_capacity(ZfCredentialStore* store, size_t required) {
    (void)store;
    (void)required;
    return false;
}
bool zf_store_record_format_is_record_name(const char* name) {
    (void)name;
    return false;
}
bool zf_store_record_format_load_index_with_buffer(
    Storage* storage,
    const char* file_name,
    ZfCredentialIndexEntry* entry,
    uint8_t* buffer,
    size_t buffer_size) {
    (void)storage;
    (void)file_name;
    (void)entry;
    (void)buffer;
    (void)buffer_size;
    return false;
}
void zf_store_recovery_cleanup_temp_files_with_buffer(
    Storage* storage,
    uint8_t* buffer,
    size_t buffer_size) {
    (void)storage;
    (void)buffer;
    (void)buffer_size;
}

/* ---------------- Helper to craft a legacy v1 SD card PIN file ---------------- */

static void write_legacy_v1_pin_file(
    Storage* storage,
    const uint8_t pin_hash[ZF_PIN_HASH_LEN],
    uint8_t retries,
    uint8_t mismatches,
    uint8_t flags) {
    ZfPinFileRecord rec = {
        .base =
            {
                .magic = ZF_PIN_FILE_MAGIC,
                .version = ZF_PIN_FILE_VERSION,
                .pin_retries = retries,
                .pin_consecutive_mismatches = mismatches,
                .flags = flags,
            },
    };
    furi_hal_random_fill_buf(rec.base.iv, sizeof(rec.base.iv));
    assert(furi_hal_crypto_enclave_load_key(FURI_HAL_CRYPTO_ENCLAVE_UNIQUE_KEY_SLOT, rec.base.iv));
    assert(furi_hal_crypto_encrypt(
        pin_hash, rec.base.encrypted_pin_hash, sizeof(rec.base.encrypted_pin_hash)));
    assert(furi_hal_crypto_enclave_unload_key(FURI_HAL_CRYPTO_ENCLAVE_UNIQUE_KEY_SLOT));

    uint8_t material[ZF_PIN_HASH_LEN + 3];
    uint8_t digest[32];
    memcpy(material, pin_hash, ZF_PIN_HASH_LEN);
    material[ZF_PIN_HASH_LEN + 0] = retries;
    material[ZF_PIN_HASH_LEN + 1] = mismatches;
    material[ZF_PIN_HASH_LEN + 2] = flags;
    zf_crypto_sha256(material, sizeof(material), digest);

    ZfPinRetrySeal seal = {
        .magic = ZF_PIN_RETRY_SEAL_MAGIC,
        .pin_retries = retries,
        .pin_consecutive_mismatches = mismatches,
        .flags = flags,
        .reserved = 0U,
    };
    memcpy(seal.digest, digest, sizeof(seal.digest));
    furi_hal_random_fill_buf(rec.retry_seal_iv, sizeof(rec.retry_seal_iv));
    assert(furi_hal_crypto_enclave_load_key(
        FURI_HAL_CRYPTO_ENCLAVE_UNIQUE_KEY_SLOT, rec.retry_seal_iv));
    assert(furi_hal_crypto_encrypt((const uint8_t*)&seal, rec.encrypted_retry_seal, sizeof(seal)));
    assert(furi_hal_crypto_enclave_unload_key(FURI_HAL_CRYPTO_ENCLAVE_UNIQUE_KEY_SLOT));

    assert(zf_storage_write_file_atomic(
        storage, ZF_PIN_FILE_PATH, ZF_PIN_FILE_TEMP_PATH, (const uint8_t*)&rec, sizeof(rec)));
}

/* ---------------- Regression Tests ---------------- */

static void test_fresh_init_without_pin(void) {
    Storage storage;
    ZfClientPinState state;
    vfs_reset(&storage);

    ZfPinInitResult r = zerofido_pin_init_with_result(&storage, &state);
    assert(r == ZfPinInitOk);
    assert(!state.pin_set);
    assert(state.pin_retries == ZF_PIN_RETRIES_MAX);
}

static void test_locked_out_pin_delete_bypass_fails_closed(void) {
    Storage storage;
    ZfClientPinState initial = {0};
    ZfClientPinState after_delete = {0};
    vfs_reset(&storage);

    initial.pin_set = true;
    initial.pin_retries = 0U;
    initial.pin_consecutive_mismatches = 3U;
    initial.pin_auth_blocked = true;
    memset(initial.pin_hash, 0x42, sizeof(initial.pin_hash));

    /* Persist locked-out PIN state (pin_set=true, retries=0) */
    assert(zf_pin_state_store_persist(&storage, &initial));
    assert(storage_file_exists(&storage, ZF_PIN_FILE_PATH));
    assert(storage_file_exists(&storage, ZF_PIN_ANCHOR_PATH));

    /* Delete removable SD card PIN file while internal flash anchor remains */
    assert(storage_common_remove(&storage, ZF_PIN_FILE_PATH) == FSE_OK);
    assert(!storage_file_exists(&storage, ZF_PIN_FILE_PATH));
    assert(storage_file_exists(&storage, ZF_PIN_ANCHOR_PATH));

    /* Expected: ZfPinInitInvalidPersistedState (not ZfPinInitOk with pin_set=false) */
    ZfPinInitResult r2 = zerofido_pin_init_with_result(&storage, &after_delete);
    assert(r2 == ZfPinInitInvalidPersistedState);
    assert(!after_delete.pin_set);
}

static void test_rollback_higher_retries_rejected(void) {
    Storage storage;
    ZfClientPinState state;
    ZfClientPinState reloaded;
    uint8_t saved_sd_file[MAX_VFS_DATA];
    size_t saved_sd_size = 0U;
    vfs_reset(&storage);

    assert(zerofido_pin_init_with_result(&storage, &state) == ZfPinInitOk);
    assert(zerofido_pin_set_plaintext(&storage, &state, "1234") == ZF_CTAP_SUCCESS);
    assert(state.pin_set);
    assert(state.pin_retries == ZF_PIN_RETRIES_MAX);

    /* Snapshot SD card PIN file at retries=8 */
    assert(zf_storage_read_file(
        &storage, ZF_PIN_FILE_PATH, saved_sd_file, sizeof(saved_sd_file), &saved_sd_size));

    /* Consume a retry (retries=7) */
    assert(zerofido_pin_verify_plaintext(&storage, &state, "9999") == ZF_CTAP_ERR_PIN_INVALID);
    assert(state.pin_retries == ZF_PIN_RETRIES_MAX - 1U);

    /* Normal reboot loads retries=7 */
    assert(zerofido_pin_init_with_result(&storage, &reloaded) == ZfPinInitOk);
    assert(reloaded.pin_set);
    assert(reloaded.pin_retries == ZF_PIN_RETRIES_MAX - 1U);

    /* Restore older SD card PIN file with higher retries=8 */
    assert(zf_storage_write_file_atomic(
        &storage, ZF_PIN_FILE_PATH, ZF_PIN_FILE_TEMP_PATH, saved_sd_file, saved_sd_size));

    /* Reboot must reject rolled-back SD card PIN file */
    assert(zerofido_pin_init_with_result(&storage, &reloaded) == ZfPinInitInvalidPersistedState);
}

static void test_rollback_older_pin_hash_same_retries_rejected(void) {
    Storage storage;
    ZfClientPinState state;
    ZfClientPinState reloaded;
    uint8_t saved_sd_file[MAX_VFS_DATA];
    size_t saved_sd_size = 0U;
    vfs_reset(&storage);

    assert(zerofido_pin_init_with_result(&storage, &state) == ZfPinInitOk);
    assert(zerofido_pin_set_plaintext(&storage, &state, "1234") == ZF_CTAP_SUCCESS);
    assert(zf_storage_read_file(
        &storage, ZF_PIN_FILE_PATH, saved_sd_file, sizeof(saved_sd_file), &saved_sd_size));

    /* Replace PIN with a different PIN (retries still 8, generation incremented) */
    assert(zerofido_pin_replace_plaintext(&storage, &state, "5678") == ZF_CTAP_SUCCESS);

    /* Restore older SD card PIN file for "1234" */
    assert(zf_storage_write_file_atomic(
        &storage, ZF_PIN_FILE_PATH, ZF_PIN_FILE_TEMP_PATH, saved_sd_file, saved_sd_size));

    assert(zerofido_pin_init_with_result(&storage, &reloaded) == ZfPinInitInvalidPersistedState);
}

static void test_legacy_v1_upgrade_creates_anchor_lazily(void) {
    Storage storage;
    ZfClientPinState state;
    uint8_t pin_hash[32];
    vfs_reset(&storage);

    zf_crypto_sha256((const uint8_t*)"2468", 4U, pin_hash);
    write_legacy_v1_pin_file(&storage, pin_hash, 5U, 1U, 0U);
    assert(!storage_file_exists(&storage, ZF_PIN_ANCHOR_PATH));

    /* First valid load succeeds and lazily creates internal flash anchor */
    assert(zerofido_pin_init_with_result(&storage, &state) == ZfPinInitOk);
    assert(state.pin_set);
    assert(state.pin_retries == 5U);
    assert(storage_file_exists(&storage, ZF_PIN_ANCHOR_PATH));

    /* Second load before any persist still succeeds */
    assert(zerofido_pin_init_with_result(&storage, &state) == ZfPinInitOk);
    assert(state.pin_set);
    assert(state.pin_retries == 5U);

    /* Deleting SD card PIN file after lazy migration fails closed */
    assert(storage_common_remove(&storage, ZF_PIN_FILE_PATH) == FSE_OK);
    assert(zerofido_pin_init_with_result(&storage, &state) == ZfPinInitInvalidPersistedState);
}

static void test_internal_flash_write_failure_fails_closed(void) {
    Storage storage;
    ZfClientPinState state;
    ZfClientPinState reloaded;
    vfs_reset(&storage);

    assert(zerofido_pin_init_with_result(&storage, &state) == ZfPinInitOk);
    assert(zerofido_pin_set_plaintext(&storage, &state, "1234") == ZF_CTAP_SUCCESS);

    /* Simulate full/unwritable internal flash during a failed PIN attempt */
    storage.fail_int_writes = true;
    uint8_t status = zerofido_pin_verify_plaintext(&storage, &state, "0000");
    assert(status == ZF_CTAP_ERR_PIN_INVALID);

    /* SD card PIN file must NOT have been deleted (fail_closed must poison, not delete) */
    assert(storage_file_exists(&storage, ZF_PIN_FILE_PATH));

    /* On next init, poisoned SD card PIN file must fail closed */
    storage.fail_int_writes = false;
    assert(zerofido_pin_init_with_result(&storage, &reloaded) == ZfPinInitInvalidPersistedState);
}

static void test_tampered_internal_anchor_fails_closed(void) {
    Storage storage;
    ZfClientPinState state;
    ZfClientPinState reloaded;
    vfs_reset(&storage);

    assert(zerofido_pin_init_with_result(&storage, &state) == ZfPinInitOk);
    assert(zerofido_pin_set_plaintext(&storage, &state, "1234") == ZF_CTAP_SUCCESS);

    VfsEntry* anchor = vfs_find(&storage, ZF_PIN_ANCHOR_PATH);
    assert(anchor != NULL);
    anchor->data[anchor->size - 1U] ^= 0x01U;

    assert(zerofido_pin_init_with_result(&storage, &reloaded) == ZfPinInitInvalidPersistedState);
}

static void test_explicit_pin_clear_removes_sd_and_anchor(void) {
    Storage storage;
    ZfClientPinState state;
    ZfClientPinState reloaded;
    vfs_reset(&storage);

    assert(zerofido_pin_init_with_result(&storage, &state) == ZfPinInitOk);
    assert(zerofido_pin_set_plaintext(&storage, &state, "1234") == ZF_CTAP_SUCCESS);
    assert(storage_file_exists(&storage, ZF_PIN_FILE_PATH));
    assert(storage_file_exists(&storage, ZF_PIN_ANCHOR_PATH));

    assert(zerofido_pin_clear(&storage, &state));
    assert(!state.pin_set);
    assert(!storage_file_exists(&storage, ZF_PIN_FILE_PATH));
    assert(!storage_file_exists(&storage, ZF_PIN_ANCHOR_PATH));

    assert(zerofido_pin_init_with_result(&storage, &reloaded) == ZfPinInitOk);
    assert(!reloaded.pin_set);
    assert(reloaded.pin_retries == ZF_PIN_RETRIES_MAX);
}

static void test_factory_reset_wipe_clears_anchor_only_after_credentials(void) {
    Storage storage;
    ZfClientPinState state;
    ZfClientPinState reloaded;
    const char* cred_path = ZF_APP_DATA_DIR "/cred_01.bin";
    const uint8_t dummy_cred[4] = {1, 2, 3, 4};
    vfs_reset(&storage);

    assert(zerofido_pin_init_with_result(&storage, &state) == ZfPinInitOk);
    assert(zerofido_pin_set_plaintext(&storage, &state, "1234") == ZF_CTAP_SUCCESS);
    assert(zf_storage_write_file_atomic(
        &storage, cred_path, ZF_APP_DATA_DIR "/cred_01.tmp", dummy_cred, sizeof(dummy_cred)));

    /* If wiping a credential file fails, internal flash anchor MUST remain intact */
    strncpy(storage.fail_remove_path, cred_path, sizeof(storage.fail_remove_path) - 1U);
    assert(!zf_store_bootstrap_wipe_app_data(&storage));
    assert(storage_file_exists(&storage, cred_path));
    assert(storage_file_exists(&storage, ZF_PIN_ANCHOR_PATH));
    assert(zerofido_pin_init_with_result(&storage, &reloaded) == ZfPinInitInvalidPersistedState);

    /* Once credential wipe succeeds, both credentials and internal anchor are cleared */
    storage.fail_remove_path[0] = '\0';
    assert(zf_store_bootstrap_wipe_app_data(&storage));
    assert(!storage_file_exists(&storage, cred_path));
    assert(!storage_file_exists(&storage, ZF_PIN_FILE_PATH));
    assert(!storage_file_exists(&storage, ZF_PIN_ANCHOR_PATH));
    assert(zerofido_pin_init_with_result(&storage, &reloaded) == ZfPinInitOk);
    assert(!reloaded.pin_set);
    assert(reloaded.pin_retries == ZF_PIN_RETRIES_MAX);
}

int main(void) {
    test_fresh_init_without_pin();
    test_locked_out_pin_delete_bypass_fails_closed();
    test_rollback_higher_retries_rejected();
    test_rollback_older_pin_hash_same_retries_rejected();
    test_legacy_v1_upgrade_creates_anchor_lazily();
    test_internal_flash_write_failure_fails_closed();
    test_tampered_internal_anchor_fails_closed();
    test_explicit_pin_clear_removes_sd_and_anchor();
    test_factory_reset_wipe_clears_anchor_only_after_credentials();
    printf("zerofido_pin_anchor: all 9 tests passed\n");
    return 0;
}
