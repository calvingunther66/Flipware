/*
 * Atomic, enclave-sealed passkey store under /ext/u2f/passkeys/.
 * Adapted from ZeroFIDO (https://github.com/MinorGlitch/zerofido, commit 358ef94)
 * Copyright (C) 2026 Alex Stoyanov
 * Licensed under GPL-3.0-or-later.
 */

#include "passkey_store.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../ctap2/cbor.h"
#include "../ctap2/crypto.h"

#ifndef U2F_HOST_TEST
#include <furi.h>
#include <furi_hal_rtc.h>
#include <storage/storage.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#endif

#define PASSKEY_RECORD_VERSION 1U
#define PASSKEY_RECORD_MAX_IO  1152U

#define PASSKEY_SEALED_MAGIC        0x46504B32UL /* "FPK2" */
#define PASSKEY_SEALED_VERSION      2U
#define PASSKEY_INNER_MAGIC         0x46504B49UL /* "FPKI" */
#define PASSKEY_SEALED_HDR_LEN      8U
#define PASSKEY_INNER_HDR_LEN       8U
#define PASSKEY_HMAC_LEN            32U
#define PASSKEY_FILENAME_RAND_BYTES 16U

#define PASSKEY_STATE_MAGIC   0x55324653UL /* "U2FS" */
#define PASSKEY_STATE_TAG_LEN 12U
#define PASSKEY_GEN_MAX       0x000FFFFFUL
#define PASSKEY_STATE_VER_V2  1U
#define PASSKEY_STATE_VER_V3  2U

#ifndef U2F_HOST_TEST
#define PASSKEY_INT_STATE_PATH INT_PATH(".u2f_passkey.state")
#define PASSKEY_INT_STATE_TMP  INT_PATH(".u2f_passkey.tmp")
#endif

typedef struct {
    uint32_t magic;
    uint32_t generation;
    uint32_t counter_floor;
    uint8_t pin_retries;
    uint8_t pin_locked_out;
    uint8_t always_uv;
    uint8_t warning_seen;
    uint8_t min_pin_length;
    uint8_t uv_pin_retries;
    uint8_t uv_pin_locked_out;
    uint8_t state_v2_init;
    uint8_t pin_set;
    uint8_t uv_pin_set;
    uint8_t reserved[10];
} PasskeyIntStatePlain;
_Static_assert(sizeof(PasskeyIntStatePlain) == 32, "PasskeyIntStatePlain must be 32 bytes");

typedef struct {
    uint8_t iv[FIDO2_WRAP_IV_LEN];
    uint8_t sealed[sizeof(PasskeyIntStatePlain)];
    uint8_t tag[PASSKEY_STATE_TAG_LEN];
} PasskeyIntStateFile;
_Static_assert(sizeof(PasskeyIntStateFile) == 60, "PasskeyIntStateFile must be < 64 bytes");

#ifdef U2F_HOST_TEST
static char host_state_path[256] = {0};
static PasskeyHostRtcGetFn host_rtc_get = NULL;
static PasskeyHostRtcSetFn host_rtc_set = NULL;
static void* host_rtc_ctx = NULL;
static uint32_t host_rtc_fallback[2] = {0, 0};

void passkey_store_set_host_test_env(
    const char* int_state_path,
    PasskeyHostRtcGetFn rtc_get,
    PasskeyHostRtcSetFn rtc_set,
    void* ctx) {
    memset(host_state_path, 0, sizeof(host_state_path));
    if(int_state_path) {
        strncpy(host_state_path, int_state_path, sizeof(host_state_path) - 1);
    }
    host_rtc_get = rtc_get;
    host_rtc_set = rtc_set;
    host_rtc_ctx = ctx;
    host_rtc_fallback[0] = 0;
    host_rtc_fallback[1] = 0;
}
#endif

enum {
    PkKeyVersion = 1,
    PkKeyCredentialId = 2,
    PkKeyRpId = 3,
    PkKeyUserId = 4,
    PkKeyUserName = 5,
    PkKeyDisplayName = 6,
    PkKeyPublicX = 7,
    PkKeyPublicY = 8,
    PkKeyPrivateWrapped = 9,
    PkKeyPrivateIv = 10,
    PkKeyCreatedAt = 11,
    PkKeyResidentKey = 12,
    PkKeyCredProtect = 13,
    PkKeyHmacSecret = 14,
    PkKeyHmacWithoutUv = 15,
    PkKeyHmacWithUv = 16,
};

static void passkey_write_le16(uint8_t* out, uint16_t v) {
    out[0] = (uint8_t)v;
    out[1] = (uint8_t)(v >> 8);
}

static uint16_t passkey_read_le16(const uint8_t* in) {
    return (uint16_t)in[0] | ((uint16_t)in[1] << 8);
}

static void passkey_write_le32(uint8_t* out, uint32_t v) {
    out[0] = (uint8_t)v;
    out[1] = (uint8_t)(v >> 8);
    out[2] = (uint8_t)(v >> 16);
    out[3] = (uint8_t)(v >> 24);
}

static uint32_t passkey_read_le32(const uint8_t* in) {
    return (uint32_t)in[0] | ((uint32_t)in[1] << 8) | ((uint32_t)in[2] << 16) |
           ((uint32_t)in[3] << 24);
}

static bool passkey_derive_mac_key(uint8_t out_key[32]) {
    static const uint8_t domain_iv[FIDO2_WRAP_IV_LEN] = {
        'F', 'P', 'K', '2', '_', 'M', 'A', 'C', '_', 'K', 'E', 'Y', '_', 'I', 'V', 0};
    static const uint8_t domain_const[32] = {'F', 'I', 'D', 'O', '2', '_', 'P', 'A', 'S', 'S', 'K',
                                             'E', 'Y', '_', 'S', 'T', 'O', 'R', 'E', '_', 'M', 'A',
                                             'C', '_', 'K', 'E', 'Y', '_', 'V', '2', 0,   0};
    return fido2_crypto_enclave_seal(domain_iv, domain_const, out_key, 32);
}

static bool passkey_ensure_mac_key(uint8_t mac_key[32], bool* mac_key_ready) {
    if(*mac_key_ready) return true;
    if(!passkey_derive_mac_key(mac_key)) return false;
    *mac_key_ready = true;
    return true;
}

static void passkey_random_filename(char out[40]) {
    static const char hex[] = "0123456789abcdef";
    uint8_t rnd[PASSKEY_FILENAME_RAND_BYTES];
    fido2_crypto_random(rnd, sizeof(rnd));
    size_t pos = 0;
    for(size_t i = 0; i < sizeof(rnd); i++) {
        out[pos++] = hex[(rnd[i] >> 4) & 0x0F];
        out[pos++] = hex[rnd[i] & 0x0F];
    }
    memcpy(out + pos, ".pk", 4);
}

static bool passkey_ends_with_pk(const char* name) {
    size_t len = strlen(name);
    return len > 3 && strcmp(name + len - 3, ".pk") == 0;
}

static bool passkey_ensure_dir(const char* dir) {
#ifndef U2F_HOST_TEST
    Storage* storage = furi_record_open(RECORD_STORAGE);
    bool ok = storage_simply_mkdir(storage, EXT_PATH("u2f")) && storage_simply_mkdir(storage, dir);
    furi_record_close(RECORD_STORAGE);
    return ok;
#else
    struct stat st;
    if(stat(dir, &st) == 0) return S_ISDIR(st.st_mode);
    return mkdir(dir, 0700) == 0;
#endif
}

bool passkey_store_atomic_write(
    const char* dir,
    const char* filename,
    const uint8_t* data,
    size_t len) {
    if(!dir || !filename || (!data && len > 0)) return false;
    if(!passkey_ensure_dir(dir)) return false;

    char final_path[192];
    char tmp_path[192];
    snprintf(final_path, sizeof(final_path), "%s/%s", dir, filename);
    snprintf(tmp_path, sizeof(tmp_path), "%s/%s.tmp", dir, filename);

#ifndef U2F_HOST_TEST
    Storage* storage = furi_record_open(RECORD_STORAGE);
    File* file = storage_file_alloc(storage);
    bool ok = false;

    storage_simply_remove(storage, tmp_path);
    if(storage_file_open(file, tmp_path, FSAM_WRITE, FSOM_CREATE_ALWAYS)) {
        size_t written = (len == 0) ? 0 : storage_file_write(file, data, len);
        bool synced = storage_file_sync(file);
        storage_file_close(file);
        if(written == len && synced) {
            storage_simply_remove(storage, final_path);
            FS_Error err = storage_common_rename(storage, tmp_path, final_path);
            ok = (err == FSE_OK);
        }
        if(!ok) {
            storage_simply_remove(storage, tmp_path);
        }
    }
    storage_file_free(file);
    furi_record_close(RECORD_STORAGE);
    return ok;
#else
    FILE* f = fopen(tmp_path, "wb");
    if(!f) return false;
    size_t written = (len == 0) ? 0 : fwrite(data, 1, len, f);
    int flush_ok = fflush(f);
    int fd = fileno(f);
    if(fd >= 0) fsync(fd);
    fclose(f);
    if(written != len || flush_ok != 0) {
        unlink(tmp_path);
        return false;
    }
    if(rename(tmp_path, final_path) != 0) {
        unlink(tmp_path);
        return false;
    }
    return true;
#endif
}

#ifndef U2F_HOST_TEST
static bool passkey_store_read_file_with_handle(
    File* file,
    const char* dir,
    const char* filename,
    uint8_t* buf,
    size_t capacity,
    size_t* out_len) {
    if(!file || !dir || !filename || !buf || !out_len) return false;
    char path[192];
    snprintf(path, sizeof(path), "%s/%s", dir, filename);

    bool ok = false;
    if(storage_file_open(file, path, FSAM_READ, FSOM_OPEN_EXISTING)) {
        uint64_t fsize = storage_file_size(file);
        if(fsize <= capacity) {
            size_t got = (fsize == 0) ? 0 : storage_file_read(file, buf, (size_t)fsize);
            if(got == (size_t)fsize) {
                *out_len = got;
                ok = true;
            }
        }
    }
    storage_file_close(file);
    return ok;
}

static bool passkey_store_remove_file_with_storage(
    Storage* storage,
    const char* dir,
    const char* filename) {
    if(!storage || !dir || !filename) return false;
    char path[192];
    snprintf(path, sizeof(path), "%s/%s", dir, filename);
    return storage_simply_remove(storage, path);
}
#endif

bool passkey_store_read_file(
    const char* dir,
    const char* filename,
    uint8_t* buf,
    size_t capacity,
    size_t* out_len) {
    if(!dir || !filename || !buf || !out_len) return false;
#ifndef U2F_HOST_TEST
    Storage* storage = furi_record_open(RECORD_STORAGE);
    File* file = storage_file_alloc(storage);
    bool ok = passkey_store_read_file_with_handle(file, dir, filename, buf, capacity, out_len);
    storage_file_free(file);
    furi_record_close(RECORD_STORAGE);
    return ok;
#else
    char path[192];
    snprintf(path, sizeof(path), "%s/%s", dir, filename);
    FILE* f = fopen(path, "rb");
    if(!f) return false;
    size_t got = fread(buf, 1, capacity, f);
    int extra = fgetc(f);
    bool err = ferror(f) != 0;
    fclose(f);
    if(err || extra != EOF) return false;
    *out_len = got;
    return true;
#endif
}

bool passkey_store_remove_file(const char* dir, const char* filename) {
    if(!dir || !filename) return false;
#ifndef U2F_HOST_TEST
    Storage* storage = furi_record_open(RECORD_STORAGE);
    bool ok = passkey_store_remove_file_with_storage(storage, dir, filename);
    furi_record_close(RECORD_STORAGE);
    return ok;
#else
    char path[192];
    snprintf(path, sizeof(path), "%s/%s", dir, filename);
    return unlink(path) == 0;
#endif
}

static bool passkey_encode_record(
    const Fido2CredentialRecord* rec,
    uint8_t* buf,
    size_t capacity,
    size_t* out_len) {
    Fido2CborEncoder enc;
    if(!fido2_cbor_encoder_init(&enc, buf, capacity)) return false;
    size_t pairs = rec->hmac_secret ? 16U : 14U;
    if(!fido2_cbor_encode_map(&enc, pairs)) return false;

    if(!fido2_cbor_encode_uint(&enc, PkKeyVersion) ||
       !fido2_cbor_encode_uint(&enc, PASSKEY_RECORD_VERSION))
        return false;
    if(!fido2_cbor_encode_uint(&enc, PkKeyCredentialId) ||
       !fido2_cbor_encode_bytes(&enc, rec->credential_id, rec->credential_id_len))
        return false;
    if(!fido2_cbor_encode_uint(&enc, PkKeyRpId) || !fido2_cbor_encode_text(&enc, rec->rp_id))
        return false;
    if(!fido2_cbor_encode_uint(&enc, PkKeyUserId) ||
       !fido2_cbor_encode_bytes(&enc, rec->user_id, rec->user_id_len))
        return false;
    if(!fido2_cbor_encode_uint(&enc, PkKeyUserName) ||
       !fido2_cbor_encode_text(&enc, rec->user_name))
        return false;
    if(!fido2_cbor_encode_uint(&enc, PkKeyDisplayName) ||
       !fido2_cbor_encode_text(&enc, rec->user_display_name))
        return false;
    if(!fido2_cbor_encode_uint(&enc, PkKeyPublicX) ||
       !fido2_cbor_encode_bytes(&enc, rec->public_x, sizeof(rec->public_x)))
        return false;
    if(!fido2_cbor_encode_uint(&enc, PkKeyPublicY) ||
       !fido2_cbor_encode_bytes(&enc, rec->public_y, sizeof(rec->public_y)))
        return false;
    if(!fido2_cbor_encode_uint(&enc, PkKeyPrivateWrapped) ||
       !fido2_cbor_encode_bytes(&enc, rec->private_wrapped, sizeof(rec->private_wrapped)))
        return false;
    if(!fido2_cbor_encode_uint(&enc, PkKeyPrivateIv) ||
       !fido2_cbor_encode_bytes(&enc, rec->private_iv, sizeof(rec->private_iv)))
        return false;
    if(!fido2_cbor_encode_uint(&enc, PkKeyCreatedAt) ||
       !fido2_cbor_encode_uint(&enc, rec->created_at))
        return false;
    if(!fido2_cbor_encode_uint(&enc, PkKeyResidentKey) ||
       !fido2_cbor_encode_bool(&enc, rec->resident_key))
        return false;
    if(!fido2_cbor_encode_uint(&enc, PkKeyCredProtect) ||
       !fido2_cbor_encode_uint(&enc, rec->cred_protect))
        return false;
    if(!fido2_cbor_encode_uint(&enc, PkKeyHmacSecret) ||
       !fido2_cbor_encode_bool(&enc, rec->hmac_secret))
        return false;

    if(rec->hmac_secret) {
        if(!fido2_cbor_encode_uint(&enc, PkKeyHmacWithoutUv) ||
           !fido2_cbor_encode_bytes(
               &enc, rec->hmac_secret_without_uv, sizeof(rec->hmac_secret_without_uv)))
            return false;
        if(!fido2_cbor_encode_uint(&enc, PkKeyHmacWithUv) ||
           !fido2_cbor_encode_bytes(
               &enc, rec->hmac_secret_with_uv, sizeof(rec->hmac_secret_with_uv)))
            return false;
    }

    *out_len = fido2_cbor_encoder_size(&enc);
    return true;
}

static bool passkey_decode_record(const uint8_t* buf, size_t len, Fido2CredentialRecord* out) {
    memset(out, 0, sizeof(*out));
    Fido2CborCursor cur;
    fido2_cbor_cursor_init(&cur, buf, len);

    size_t pairs = 0;
    if(!fido2_cbor_read_map_start(&cur, &pairs)) return false;

    uint32_t seen_mask = 0;
    for(size_t i = 0; i < pairs; i++) {
        uint64_t key = 0;
        if(!fido2_cbor_read_uint(&cur, &key)) return false;
        switch(key) {
        case PkKeyVersion: {
            uint64_t v = 0;
            if(!fido2_cbor_read_uint(&cur, &v) || v != PASSKEY_RECORD_VERSION) return false;
            seen_mask |= (1U << 0);
            break;
        }
        case PkKeyCredentialId: {
            const uint8_t* p = NULL;
            size_t n = 0;
            if(!fido2_cbor_read_bytes_ptr(&cur, &p, &n) || n != FIDO2_CREDENTIAL_ID_LEN)
                return false;
            memcpy(out->credential_id, p, n);
            out->credential_id_len = n;
            seen_mask |= (1U << 1);
            break;
        }
        case PkKeyRpId: {
            const uint8_t* p = NULL;
            size_t n = 0;
            if(!fido2_cbor_read_text_ptr(&cur, &p, &n) || n == 0 || n >= sizeof(out->rp_id))
                return false;
            memcpy(out->rp_id, p, n);
            out->rp_id[n] = '\0';
            seen_mask |= (1U << 2);
            break;
        }
        case PkKeyUserId: {
            const uint8_t* p = NULL;
            size_t n = 0;
            if(!fido2_cbor_read_bytes_ptr(&cur, &p, &n) || n > sizeof(out->user_id)) return false;
            if(n > 0) memcpy(out->user_id, p, n);
            out->user_id_len = n;
            seen_mask |= (1U << 3);
            break;
        }
        case PkKeyUserName: {
            const uint8_t* p = NULL;
            size_t n = 0;
            if(!fido2_cbor_read_text_ptr(&cur, &p, &n) || n >= sizeof(out->user_name))
                return false;
            if(n > 0) memcpy(out->user_name, p, n);
            out->user_name[n] = '\0';
            seen_mask |= (1U << 4);
            break;
        }
        case PkKeyDisplayName: {
            const uint8_t* p = NULL;
            size_t n = 0;
            if(!fido2_cbor_read_text_ptr(&cur, &p, &n) || n >= sizeof(out->user_display_name))
                return false;
            if(n > 0) memcpy(out->user_display_name, p, n);
            out->user_display_name[n] = '\0';
            seen_mask |= (1U << 5);
            break;
        }
        case PkKeyPublicX: {
            const uint8_t* p = NULL;
            size_t n = 0;
            if(!fido2_cbor_read_bytes_ptr(&cur, &p, &n) || n != FIDO2_PUBLIC_KEY_LEN) return false;
            memcpy(out->public_x, p, n);
            seen_mask |= (1U << 6);
            break;
        }
        case PkKeyPublicY: {
            const uint8_t* p = NULL;
            size_t n = 0;
            if(!fido2_cbor_read_bytes_ptr(&cur, &p, &n) || n != FIDO2_PUBLIC_KEY_LEN) return false;
            memcpy(out->public_y, p, n);
            seen_mask |= (1U << 7);
            break;
        }
        case PkKeyPrivateWrapped: {
            const uint8_t* p = NULL;
            size_t n = 0;
            if(!fido2_cbor_read_bytes_ptr(&cur, &p, &n) || n != FIDO2_PRIVATE_KEY_LEN)
                return false;
            memcpy(out->private_wrapped, p, n);
            seen_mask |= (1U << 8);
            break;
        }
        case PkKeyPrivateIv: {
            const uint8_t* p = NULL;
            size_t n = 0;
            if(!fido2_cbor_read_bytes_ptr(&cur, &p, &n) || n != FIDO2_WRAP_IV_LEN) return false;
            memcpy(out->private_iv, p, n);
            seen_mask |= (1U << 9);
            break;
        }
        case PkKeyCreatedAt: {
            uint64_t v = 0;
            if(!fido2_cbor_read_uint(&cur, &v) || v > UINT32_MAX) return false;
            out->created_at = (uint32_t)v;
            seen_mask |= (1U << 10);
            break;
        }
        case PkKeyResidentKey:
            if(!fido2_cbor_read_bool(&cur, &out->resident_key)) return false;
            seen_mask |= (1U << 11);
            break;
        case PkKeyCredProtect: {
            uint64_t v = 0;
            if(!fido2_cbor_read_uint(&cur, &v) || v < FIDO2_CRED_PROTECT_UV_OPTIONAL ||
               v > FIDO2_CRED_PROTECT_UV_REQUIRED)
                return false;
            out->cred_protect = (uint8_t)v;
            seen_mask |= (1U << 12);
            break;
        }
        case PkKeyHmacSecret:
            if(!fido2_cbor_read_bool(&cur, &out->hmac_secret)) return false;
            seen_mask |= (1U << 13);
            break;
        case PkKeyHmacWithoutUv: {
            const uint8_t* p = NULL;
            size_t n = 0;
            if(!fido2_cbor_read_bytes_ptr(&cur, &p, &n) || n != FIDO2_HMAC_SECRET_LEN)
                return false;
            memcpy(out->hmac_secret_without_uv, p, n);
            break;
        }
        case PkKeyHmacWithUv: {
            const uint8_t* p = NULL;
            size_t n = 0;
            if(!fido2_cbor_read_bytes_ptr(&cur, &p, &n) || n != FIDO2_HMAC_SECRET_LEN)
                return false;
            memcpy(out->hmac_secret_with_uv, p, n);
            break;
        }
        default:
            if(!fido2_cbor_skip(&cur)) return false;
            break;
        }
    }

    if(cur.ptr != cur.end || (seen_mask & 0x3FFFU) != 0x3FFFU) {
        return false;
    }
    out->in_use = true;
    return true;
}

static bool passkey_seal_record_file(
    const uint8_t* cbor,
    size_t cbor_len,
    uint8_t* out,
    size_t out_cap,
    size_t* out_len) {
    if(!cbor || !out || !out_len || cbor_len == 0 || cbor_len > UINT16_MAX) return false;
    size_t inner_len = PASSKEY_INNER_HDR_LEN + cbor_len;
    size_t padded_len = ((inner_len + 15U) / 16U) * 16U;
    size_t total_len = PASSKEY_SEALED_HDR_LEN + FIDO2_WRAP_IV_LEN + padded_len + PASSKEY_HMAC_LEN;
    if(total_len > out_cap || padded_len > PASSKEY_RECORD_MAX_IO) return false;

    uint8_t* plain = malloc(padded_len);
    if(!plain) return false;
    memset(plain, 0, padded_len);
    passkey_write_le32(plain, PASSKEY_INNER_MAGIC);
    passkey_write_le16(plain + 4, (uint16_t)cbor_len);
    passkey_write_le16(plain + 6, 0);
    memcpy(plain + PASSKEY_INNER_HDR_LEN, cbor, cbor_len);

    passkey_write_le32(out, PASSKEY_SEALED_MAGIC);
    passkey_write_le32(out + 4, PASSKEY_SEALED_VERSION);
    uint8_t* iv = out + PASSKEY_SEALED_HDR_LEN;
    uint8_t* ct = iv + FIDO2_WRAP_IV_LEN;
    uint8_t* tag = ct + padded_len;

    fido2_crypto_random(iv, FIDO2_WRAP_IV_LEN);
    uint8_t mac_key[32];
    bool ok = passkey_derive_mac_key(mac_key) &&
              fido2_crypto_enclave_seal(iv, plain, ct, padded_len) &&
              fido2_crypto_hmac_sha256(
                  mac_key,
                  sizeof(mac_key),
                  out,
                  PASSKEY_SEALED_HDR_LEN + FIDO2_WRAP_IV_LEN + padded_len,
                  tag);

    fido2_crypto_secure_zero(mac_key, sizeof(mac_key));
    fido2_crypto_secure_zero(plain, padded_len);
    free(plain);
    if(ok) *out_len = total_len;
    return ok;
}

static bool passkey_unseal_record_file(
    const uint8_t* file_data,
    size_t file_len,
    const uint8_t mac_key[32],
    Fido2CredentialRecord* rec) {
    size_t min_len = PASSKEY_SEALED_HDR_LEN + FIDO2_WRAP_IV_LEN + 16U + PASSKEY_HMAC_LEN;
    if(!file_data || !mac_key || !rec || file_len < min_len) return false;

    if(passkey_read_le32(file_data) != PASSKEY_SEALED_MAGIC ||
       passkey_read_le32(file_data + 4) != PASSKEY_SEALED_VERSION) {
        return false;
    }

    size_t authed_len = file_len - PASSKEY_HMAC_LEN;
    size_t ct_len = authed_len - PASSKEY_SEALED_HDR_LEN - FIDO2_WRAP_IV_LEN;
    if(ct_len == 0 || (ct_len % 16U) != 0 || ct_len > PASSKEY_RECORD_MAX_IO) return false;

    const uint8_t* iv = file_data + PASSKEY_SEALED_HDR_LEN;
    const uint8_t* ct = iv + FIDO2_WRAP_IV_LEN;
    const uint8_t* tag = file_data + authed_len;

    uint8_t expected_tag[32];
    bool mac_ok = fido2_crypto_hmac_sha256(mac_key, 32, file_data, authed_len, expected_tag) &&
                  fido2_crypto_constant_time_equal(tag, expected_tag, PASSKEY_HMAC_LEN);
    fido2_crypto_secure_zero(expected_tag, sizeof(expected_tag));
    if(!mac_ok) return false;

    uint8_t* plain = malloc(ct_len);
    if(!plain) return false;

    bool ok = fido2_crypto_enclave_unseal(iv, ct, plain, ct_len);
    if(ok) {
        uint32_t inner_magic = passkey_read_le32(plain);
        uint16_t cbor_len = passkey_read_le16(plain + 4);
        if(inner_magic != PASSKEY_INNER_MAGIC || cbor_len == 0 ||
           (size_t)cbor_len > ct_len - PASSKEY_INNER_HDR_LEN) {
            ok = false;
        } else {
            ok = passkey_decode_record(plain + PASSKEY_INNER_HDR_LEN, cbor_len, rec);
        }
    }

    fido2_crypto_secure_zero(plain, ct_len);
    free(plain);
    return ok;
}

static void passkey_index_from_record(
    const Fido2CredentialRecord* rec,
    const char* filename,
    Fido2CredentialIndexEntry* entry) {
    memset(entry, 0, sizeof(*entry));
    entry->in_use = rec->in_use;
    entry->resident_key = rec->resident_key;
    memcpy(entry->credential_id, rec->credential_id, rec->credential_id_len);
    entry->credential_id_len = (uint8_t)rec->credential_id_len;
    fido2_crypto_sha256((const uint8_t*)rec->rp_id, strlen(rec->rp_id), entry->rp_id_hash);
    strncpy(entry->rp_id, rec->rp_id, sizeof(entry->rp_id) - 1);
    strncpy(entry->user_name, rec->user_name, sizeof(entry->user_name) - 1);
    if(filename) {
        strncpy(entry->filename, filename, sizeof(entry->filename) - 1);
    }
    entry->created_at = rec->created_at;
    entry->cred_protect = rec->cred_protect;
}

bool passkey_store_init(Fido2CredentialStore* store, const char* dir) {
    if(!store || !dir) return false;
    memset(store, 0, sizeof(*store));
    if(!fido2_crypto_enclave_ensure()) return false;
    if(!passkey_ensure_dir(dir)) return false;

    uint8_t* io = malloc(PASSKEY_RECORD_MAX_IO);
    Fido2CredentialRecord* rec = malloc(sizeof(Fido2CredentialRecord));
    if(!io || !rec) {
        free(io);
        free(rec);
        return false;
    }

    uint8_t mac_key[32] = {0};
    bool mac_key_ready = false;

#ifndef U2F_HOST_TEST
    Storage* storage = furi_record_open(RECORD_STORAGE);
    File* dir_file = storage_file_alloc(storage);
    File* entry_file = storage_file_alloc(storage);
    FileInfo fileinfo;
    char name[128];
    if(storage_dir_open(dir_file, dir)) {
        while(store->count < FIDO2_MAX_CREDENTIALS &&
              storage_dir_read(dir_file, &fileinfo, name, sizeof(name))) {
            if(file_info_is_dir(&fileinfo) || !passkey_ends_with_pk(name)) continue;
            size_t flen = 0;
            if(passkey_store_read_file_with_handle(
                   entry_file, dir, name, io, PASSKEY_RECORD_MAX_IO, &flen) &&
               passkey_ensure_mac_key(mac_key, &mac_key_ready) &&
               passkey_unseal_record_file(io, flen, mac_key, rec)) {
                passkey_index_from_record(rec, name, &store->entries[store->count++]);
            }
        }
        storage_dir_close(dir_file);
    }
    storage_file_free(entry_file);
    storage_file_free(dir_file);
    furi_record_close(RECORD_STORAGE);
#else
    DIR* d = opendir(dir);
    if(d) {
        struct dirent* ent;
        while(store->count < FIDO2_MAX_CREDENTIALS && (ent = readdir(d)) != NULL) {
            if(!passkey_ends_with_pk(ent->d_name)) continue;
            size_t flen = 0;
            if(passkey_store_read_file(dir, ent->d_name, io, PASSKEY_RECORD_MAX_IO, &flen) &&
               passkey_ensure_mac_key(mac_key, &mac_key_ready) &&
               passkey_unseal_record_file(io, flen, mac_key, rec)) {
                passkey_index_from_record(rec, ent->d_name, &store->entries[store->count++]);
            }
        }
        closedir(d);
    }
#endif

    fido2_crypto_secure_zero(mac_key, sizeof(mac_key));
    fido2_crypto_secure_zero(io, PASSKEY_RECORD_MAX_IO);
    fido2_crypto_secure_zero(rec, sizeof(*rec));
    free(io);
    free(rec);
    return true;
}

bool passkey_store_prepare_credential(
    Fido2CredentialRecord* record,
    const char* rp_id,
    const uint8_t* user_id,
    size_t user_id_len,
    const char* user_name,
    const char* user_display_name,
    bool resident_key,
    uint8_t cred_protect,
    bool hmac_secret) {
    if(!record || !rp_id || !rp_id[0] || strlen(rp_id) >= sizeof(record->rp_id) ||
       user_id_len > sizeof(record->user_id)) {
        return false;
    }

    memset(record, 0, sizeof(*record));
    uint8_t priv[FIDO2_PRIVATE_KEY_LEN];
    if(!fido2_crypto_p256_generate_keypair(priv, record->public_x, record->public_y)) {
        return false;
    }

    fido2_crypto_random(record->private_iv, sizeof(record->private_iv));
    if(!fido2_crypto_enclave_seal(
           record->private_iv, priv, record->private_wrapped, sizeof(priv))) {
        fido2_crypto_secure_zero(priv, sizeof(priv));
        fido2_crypto_secure_zero(record, sizeof(*record));
        return false;
    }
    fido2_crypto_secure_zero(priv, sizeof(priv));

    fido2_crypto_random(record->credential_id, FIDO2_CREDENTIAL_ID_LEN);
    record->credential_id_len = FIDO2_CREDENTIAL_ID_LEN;
    strncpy(record->rp_id, rp_id, sizeof(record->rp_id) - 1);
    if(user_id && user_id_len > 0) {
        memcpy(record->user_id, user_id, user_id_len);
    }
    record->user_id_len = user_id_len;
    if(user_name) {
        strncpy(record->user_name, user_name, sizeof(record->user_name) - 1);
    }
    if(user_display_name) {
        strncpy(
            record->user_display_name, user_display_name, sizeof(record->user_display_name) - 1);
    }
    record->resident_key = resident_key;
    record->cred_protect = cred_protect ? cred_protect : FIDO2_CRED_PROTECT_UV_OPTIONAL;
    record->hmac_secret = hmac_secret;
    if(hmac_secret) {
        fido2_crypto_random(
            record->hmac_secret_without_uv, sizeof(record->hmac_secret_without_uv));
        fido2_crypto_random(record->hmac_secret_with_uv, sizeof(record->hmac_secret_with_uv));
    }
#ifndef U2F_HOST_TEST
    record->created_at = furi_hal_rtc_get_timestamp();
#else
    record->created_at = (uint32_t)time(NULL);
#endif
    record->in_use = true;
    return true;
}

static bool passkey_filename_in_use(const Fido2CredentialStore* store, const char* fname) {
    for(size_t i = 0; i < store->count; i++) {
        if(store->entries[i].in_use && strcmp(store->entries[i].filename, fname) == 0) {
            return true;
        }
    }
    return false;
}

bool passkey_store_add(
    Fido2CredentialStore* store,
    const char* dir,
    const Fido2CredentialRecord* record) {
    if(!store || !dir || !record || !record->in_use || store->count >= FIDO2_MAX_CREDENTIALS) {
        return false;
    }

    uint8_t* cbor = malloc(PASSKEY_RECORD_MAX_IO);
    uint8_t* sealed = malloc(PASSKEY_RECORD_MAX_IO);
    if(!cbor || !sealed) {
        free(cbor);
        free(sealed);
        return false;
    }

    char fname[40];
    do {
        passkey_random_filename(fname);
    } while(passkey_filename_in_use(store, fname));

    size_t cbor_len = 0;
    size_t sealed_len = 0;
    bool ok =
        passkey_encode_record(record, cbor, PASSKEY_RECORD_MAX_IO, &cbor_len) &&
        passkey_seal_record_file(cbor, cbor_len, sealed, PASSKEY_RECORD_MAX_IO, &sealed_len) &&
        passkey_store_atomic_write(dir, fname, sealed, sealed_len);

    fido2_crypto_secure_zero(cbor, PASSKEY_RECORD_MAX_IO);
    fido2_crypto_secure_zero(sealed, PASSKEY_RECORD_MAX_IO);
    free(cbor);
    free(sealed);
    if(!ok) return false;

    passkey_index_from_record(record, fname, &store->entries[store->count++]);
    return true;
}

bool passkey_store_load_by_index(
    const Fido2CredentialStore* store,
    const char* dir,
    size_t index,
    Fido2CredentialRecord* out_record) {
    if(!store || !dir || !out_record || index >= store->count) return false;
    const Fido2CredentialIndexEntry* entry = &store->entries[index];
    if(!entry->in_use || !entry->filename[0]) return false;

    uint8_t* io = malloc(PASSKEY_RECORD_MAX_IO);
    if(!io) return false;
    size_t io_len = 0;
    uint8_t mac_key[32] = {0};
    bool ok = passkey_store_read_file(dir, entry->filename, io, PASSKEY_RECORD_MAX_IO, &io_len) &&
              passkey_derive_mac_key(mac_key) &&
              passkey_unseal_record_file(io, io_len, mac_key, out_record);
    fido2_crypto_secure_zero(mac_key, sizeof(mac_key));
    fido2_crypto_secure_zero(io, PASSKEY_RECORD_MAX_IO);
    free(io);
    return ok;
}

bool passkey_store_delete_by_index(Fido2CredentialStore* store, const char* dir, size_t index) {
    if(!store || !dir || index >= store->count) return false;
    if(store->entries[index].filename[0]) {
        passkey_store_remove_file(dir, store->entries[index].filename);
    }

    for(size_t i = index; i + 1 < store->count; i++) {
        store->entries[i] = store->entries[i + 1];
    }
    memset(&store->entries[store->count - 1], 0, sizeof(store->entries[0]));
    store->count--;
    return true;
}

bool passkey_store_update_user_info(
    Fido2CredentialStore* store,
    const char* dir,
    size_t index,
    const uint8_t* user_id,
    size_t user_id_len,
    const char* user_name,
    const char* user_display_name) {
    if(!store || !dir || index >= store->count || !user_id ||
       user_id_len > FIDO2_MAX_USER_ID_LEN) {
        return false;
    }
    Fido2CredentialRecord* rec = malloc(sizeof(Fido2CredentialRecord));
    uint8_t* cbor = malloc(PASSKEY_RECORD_MAX_IO);
    uint8_t* sealed = malloc(PASSKEY_RECORD_MAX_IO);
    if(!rec || !cbor || !sealed) {
        free(rec);
        free(cbor);
        free(sealed);
        return false;
    }

    bool ok = passkey_store_load_by_index(store, dir, index, rec);
    if(ok) {
        if(user_id_len > 0) memcpy(rec->user_id, user_id, user_id_len);
        rec->user_id_len = user_id_len;
        memset(rec->user_name, 0, sizeof(rec->user_name));
        if(user_name && user_name[0]) {
            strncpy(rec->user_name, user_name, sizeof(rec->user_name) - 1);
        }
        memset(rec->user_display_name, 0, sizeof(rec->user_display_name));
        if(user_display_name && user_display_name[0]) {
            strncpy(rec->user_display_name, user_display_name, sizeof(rec->user_display_name) - 1);
        }

        size_t cbor_len = 0;
        size_t sealed_len = 0;
        ok =
            passkey_encode_record(rec, cbor, PASSKEY_RECORD_MAX_IO, &cbor_len) &&
            passkey_seal_record_file(cbor, cbor_len, sealed, PASSKEY_RECORD_MAX_IO, &sealed_len) &&
            passkey_store_atomic_write(dir, store->entries[index].filename, sealed, sealed_len);
        if(ok) {
            memset(store->entries[index].user_name, 0, sizeof(store->entries[index].user_name));
            if(rec->user_name[0]) {
                strncpy(
                    store->entries[index].user_name,
                    rec->user_name,
                    sizeof(store->entries[index].user_name) - 1);
            }
        }
    }

    fido2_crypto_secure_zero(rec, sizeof(*rec));
    fido2_crypto_secure_zero(cbor, PASSKEY_RECORD_MAX_IO);
    fido2_crypto_secure_zero(sealed, PASSKEY_RECORD_MAX_IO);
    free(rec);
    free(cbor);
    free(sealed);
    return ok;
}

static bool passkey_record_matches_user(
    const Fido2CredentialRecord* rec,
    const char* rp_id,
    const uint8_t* user_id,
    size_t user_id_len) {
    return strcmp(rec->rp_id, rp_id) == 0 && rec->user_id_len == user_id_len &&
           (user_id_len == 0 || memcmp(rec->user_id, user_id, user_id_len) == 0);
}

bool passkey_store_has_resident_for_user(
    const Fido2CredentialStore* store,
    const char* dir,
    const char* rp_id,
    const uint8_t* user_id,
    size_t user_id_len) {
    if(!store || !dir || !rp_id || (user_id_len > 0 && !user_id)) return false;
    if(store->count == 0) return false;
    uint8_t rp_hash[32];
    fido2_crypto_sha256((const uint8_t*)rp_id, strlen(rp_id), rp_hash);

    Fido2CredentialRecord* rec = malloc(sizeof(Fido2CredentialRecord));
    if(!rec) return false;

    bool found = false;
    for(size_t i = store->count; i > 0; i--) {
        size_t idx = i - 1;
        if(!store->entries[idx].resident_key ||
           memcmp(store->entries[idx].rp_id_hash, rp_hash, 32) != 0) {
            continue;
        }
        if(passkey_store_load_by_index(store, dir, idx, rec) &&
           passkey_record_matches_user(rec, rp_id, user_id, user_id_len)) {
            found = true;
            break;
        }
    }

    fido2_crypto_secure_zero(rec, sizeof(*rec));
    free(rec);
    return found;
}

bool passkey_store_delete_resident_for_user(
    Fido2CredentialStore* store,
    const char* dir,
    const char* rp_id,
    const uint8_t* user_id,
    size_t user_id_len) {
    if(!store || !dir || !rp_id || (user_id_len > 0 && !user_id)) return false;
    uint8_t rp_hash[32];
    fido2_crypto_sha256((const uint8_t*)rp_id, strlen(rp_id), rp_hash);

    Fido2CredentialRecord* rec = malloc(sizeof(Fido2CredentialRecord));
    if(!rec) return false;

    for(size_t i = store->count; i > 0; i--) {
        size_t idx = i - 1;
        if(!store->entries[idx].resident_key ||
           memcmp(store->entries[idx].rp_id_hash, rp_hash, 32) != 0) {
            continue;
        }
        if(passkey_store_load_by_index(store, dir, idx, rec)) {
            if(passkey_record_matches_user(rec, rp_id, user_id, user_id_len)) {
                passkey_store_delete_by_index(store, dir, idx);
            }
        }
    }

    fido2_crypto_secure_zero(rec, sizeof(*rec));
    free(rec);
    return true;
}

bool passkey_store_wipe_all(Fido2CredentialStore* store, const char* dir) {
    if(!store || !dir) return false;
#ifndef U2F_HOST_TEST
    Storage* storage = furi_record_open(RECORD_STORAGE);
    while(store->count > 0) {
        size_t idx = store->count - 1;
        if(store->entries[idx].filename[0]) {
            passkey_store_remove_file_with_storage(storage, dir, store->entries[idx].filename);
        }
        memset(&store->entries[idx], 0, sizeof(store->entries[0]));
        store->count--;
    }
    passkey_store_remove_file_with_storage(storage, dir, "pin.dat");
    passkey_store_remove_file_with_storage(storage, dir, "uv_pin.dat");

    /* Also remove any remaining .pk files (e.g. from a rejected/corrupt store) */
    File* dir_file = storage_file_alloc(storage);
    FileInfo fileinfo;
    char name[128];
    if(storage_dir_open(dir_file, dir)) {
        while(storage_dir_read(dir_file, &fileinfo, name, sizeof(name))) {
            if(!file_info_is_dir(&fileinfo) && passkey_ends_with_pk(name)) {
                passkey_store_remove_file_with_storage(storage, dir, name);
            }
        }
        storage_dir_close(dir_file);
    }
    storage_file_free(dir_file);
    furi_record_close(RECORD_STORAGE);
#else
    while(store->count > 0) {
        passkey_store_delete_by_index(store, dir, store->count - 1);
    }
    passkey_store_remove_file(dir, "pin.dat");
    passkey_store_remove_file(dir, "uv_pin.dat");

    /* Also remove any remaining .pk files (e.g. from a rejected/corrupt store) */
    DIR* d = opendir(dir);
    if(d) {
        struct dirent* ent;
        while((ent = readdir(d)) != NULL) {
            if(passkey_ends_with_pk(ent->d_name)) {
                passkey_store_remove_file(dir, ent->d_name);
            }
        }
        closedir(d);
    }
#endif
    return true;
}

static uint32_t passkey_rtc_read(uint8_t idx) {
#ifndef U2F_HOST_TEST
    return furi_hal_rtc_get_register(
        idx == 0 ? FuriHalRtcRegisterPasskeyEpoch : FuriHalRtcRegisterPasskeyTag);
#else
    if(host_rtc_get) return host_rtc_get(idx, host_rtc_ctx);
    return host_rtc_fallback[idx];
#endif
}

static void passkey_rtc_write(uint8_t idx, uint32_t value) {
#ifndef U2F_HOST_TEST
    furi_hal_rtc_set_register(
        idx == 0 ? FuriHalRtcRegisterPasskeyEpoch : FuriHalRtcRegisterPasskeyTag, value);
#else
    if(host_rtc_set) {
        host_rtc_set(idx, value, host_rtc_ctx);
    } else {
        host_rtc_fallback[idx] = value;
    }
#endif
}

static uint32_t passkey_rtc_pack_epoch(const PasskeyStoreState* state) {
    uint32_t gen = state->generation & PASSKEY_GEN_MAX;
    uint32_t uv_retries = (uint32_t)(state->uv_pin_retries & 0x0FU);
    uint32_t retries = (uint32_t)(state->pin_retries & 0x0FU);
    uint32_t locked = state->pin_locked_out ? 1UL : 0UL;
    uint32_t uv_locked = state->uv_pin_locked_out ? 1UL : 0UL;
    return (gen << 12) | (uv_retries << 8) | (retries << 4) | (locked << 3) | (uv_locked << 2) |
           0x1UL;
}

static bool passkey_rtc_compute_tag_ex(
    const PasskeyStoreState* state,
    bool legacy_v2,
    const uint8_t mac_key[32],
    uint32_t* out_tag) {
    if(!state || !mac_key || !out_tag) return false;
    uint8_t msg[13 + 15];
    memcpy(msg, "RTC_ANCHOR_V", 12);
    msg[12] = legacy_v2 ? '2' : '3';
    passkey_write_le32(msg + 13, state->generation);
    passkey_write_le32(msg + 17, state->counter_floor);
    msg[21] = state->pin_retries;
    msg[22] = state->pin_locked_out ? 1U : 0U;
    msg[23] = state->uv_pin_retries;
    msg[24] = state->uv_pin_locked_out ? 1U : 0U;
    msg[25] = state->min_pin_length;
    size_t msg_len = 26;
    if(!legacy_v2) {
        msg[26] = state->pin_set ? 1U : 0U;
        msg[27] = state->uv_pin_set ? 1U : 0U;
        msg_len = 28;
    }

    uint8_t digest[32];
    bool ok = fido2_crypto_hmac_sha256(mac_key, 32, msg, msg_len, digest);
    if(ok) {
        *out_tag = passkey_read_le32(digest);
    }
    fido2_crypto_secure_zero(digest, sizeof(digest));
    return ok;
}

static bool passkey_rtc_compute_tag(
    const PasskeyStoreState* state,
    const uint8_t mac_key[32],
    uint32_t* out_tag) {
    return passkey_rtc_compute_tag_ex(state, false, mac_key, out_tag);
}

static bool passkey_int_read_file(PasskeyIntStateFile* out_file) {
#ifndef U2F_HOST_TEST
    Storage* storage = furi_record_open(RECORD_STORAGE);
    File* file = storage_file_alloc(storage);
    bool ok = false;
    if(storage_file_open(file, PASSKEY_INT_STATE_PATH, FSAM_READ, FSOM_OPEN_EXISTING)) {
        if(storage_file_size(file) == sizeof(*out_file)) {
            ok = storage_file_read(file, out_file, sizeof(*out_file)) == sizeof(*out_file);
        }
        storage_file_close(file);
    }
    storage_file_free(file);
    furi_record_close(RECORD_STORAGE);
    return ok;
#else
    if(!host_state_path[0]) return false;
    FILE* f = fopen(host_state_path, "rb");
    if(!f) return false;
    size_t got = fread(out_file, 1, sizeof(*out_file), f);
    int extra = fgetc(f);
    fclose(f);
    return got == sizeof(*out_file) && extra == EOF;
#endif
}

static bool passkey_int_write_file(const PasskeyIntStateFile* in_file) {
#ifndef U2F_HOST_TEST
    Storage* storage = furi_record_open(RECORD_STORAGE);
    File* file = storage_file_alloc(storage);
    bool ok = false;
    storage_simply_remove(storage, PASSKEY_INT_STATE_TMP);
    if(storage_file_open(file, PASSKEY_INT_STATE_TMP, FSAM_WRITE, FSOM_CREATE_ALWAYS)) {
        size_t written = storage_file_write(file, in_file, sizeof(*in_file));
        bool synced = storage_file_sync(file);
        storage_file_close(file);
        if(written == sizeof(*in_file) && synced) {
            storage_simply_remove(storage, PASSKEY_INT_STATE_PATH);
            ok =
                (storage_common_rename(storage, PASSKEY_INT_STATE_TMP, PASSKEY_INT_STATE_PATH) ==
                 FSE_OK);
        }
        if(!ok) storage_simply_remove(storage, PASSKEY_INT_STATE_TMP);
    }
    storage_file_free(file);
    furi_record_close(RECORD_STORAGE);
    return ok;
#else
    if(!host_state_path[0]) return true;
    char tmp[264];
    snprintf(tmp, sizeof(tmp), "%s.tmp", host_state_path);
    FILE* f = fopen(tmp, "wb");
    if(!f) return false;
    size_t written = fwrite(in_file, 1, sizeof(*in_file), f);
    int flush_ok = fflush(f);
    int fd = fileno(f);
    if(fd >= 0) fsync(fd);
    fclose(f);
    if(written != sizeof(*in_file) || flush_ok != 0 || rename(tmp, host_state_path) != 0) {
        unlink(tmp);
        return false;
    }
    return true;
#endif
}

static bool passkey_int_unseal(
    const PasskeyIntStateFile* file,
    const uint8_t mac_key[32],
    PasskeyIntStatePlain* out_plain) {
    if(!file || !mac_key || !out_plain) return false;

    uint8_t digest[32];
    bool mac_ok =
        fido2_crypto_hmac_sha256(
            mac_key, 32, (const uint8_t*)file, sizeof(file->iv) + sizeof(file->sealed), digest) &&
        fido2_crypto_constant_time_equal(file->tag, digest, sizeof(file->tag));
    fido2_crypto_secure_zero(digest, sizeof(digest));
    if(!mac_ok) {
        return false;
    }

    bool ok = fido2_crypto_enclave_unseal(
        file->iv, file->sealed, (uint8_t*)out_plain, sizeof(*out_plain));
    if(!ok || out_plain->magic != PASSKEY_STATE_MAGIC ||
       out_plain->pin_retries > FIDO2_PIN_RETRIES_MAX ||
       (out_plain->state_v2_init != 0 && out_plain->uv_pin_retries > FIDO2_UV_PIN_RETRIES_MAX)) {
        fido2_crypto_secure_zero(out_plain, sizeof(*out_plain));
        return false;
    }
    return true;
}

static bool
    passkey_state_persist_raw_with_key(const PasskeyStoreState* state, const uint8_t mac_key[32]) {
    PasskeyIntStatePlain plain = {
        .magic = PASSKEY_STATE_MAGIC,
        .generation = state->generation,
        .counter_floor = state->counter_floor,
        .pin_retries = state->pin_retries,
        .pin_locked_out = state->pin_locked_out ? 1U : 0U,
        .always_uv = state->always_uv ? 1U : 0U,
        .warning_seen = state->warning_seen ? 1U : 0U,
        .min_pin_length = state->min_pin_length ? state->min_pin_length : FIDO2_MIN_PIN_LENGTH,
        .uv_pin_retries = state->uv_pin_retries,
        .uv_pin_locked_out = state->uv_pin_locked_out ? 1U : 0U,
        .state_v2_init = PASSKEY_STATE_VER_V3,
        .pin_set = state->pin_set ? 1U : 0U,
        .uv_pin_set = state->uv_pin_set ? 1U : 0U,
    };

    PasskeyIntStateFile file;
    memset(&file, 0, sizeof(file));
    fido2_crypto_random(file.iv, sizeof(file.iv));

    uint8_t digest[32];
    uint32_t rtc_tag = 0;
    bool ok =
        fido2_crypto_enclave_seal(file.iv, (const uint8_t*)&plain, file.sealed, sizeof(plain)) &&
        fido2_crypto_hmac_sha256(
            mac_key, 32, (const uint8_t*)&file, sizeof(file.iv) + sizeof(file.sealed), digest) &&
        passkey_rtc_compute_tag(state, mac_key, &rtc_tag);
    if(ok) {
        memcpy(file.tag, digest, sizeof(file.tag));
        ok = passkey_int_write_file(&file);
        if(ok) {
            passkey_rtc_write(0, passkey_rtc_pack_epoch(state));
            passkey_rtc_write(1, rtc_tag);
        }
    }

    fido2_crypto_secure_zero(&plain, sizeof(plain));
    fido2_crypto_secure_zero(&file, sizeof(file));
    fido2_crypto_secure_zero(digest, sizeof(digest));
    return ok;
}

static bool passkey_state_persist_raw(const PasskeyStoreState* state) {
    uint8_t mac_key[32] = {0};
    bool ok = passkey_derive_mac_key(mac_key) &&
              passkey_state_persist_raw_with_key(state, mac_key);
    fido2_crypto_secure_zero(mac_key, sizeof(mac_key));
    return ok;
}

bool passkey_state_load(PasskeyStoreState* state) {
    if(!state) return false;
    memset(state, 0, sizeof(*state));
    if(!fido2_crypto_enclave_ensure()) return false;

    uint32_t rtc_epoch = passkey_rtc_read(0);
    uint32_t rtc_tag = passkey_rtc_read(1);

    uint8_t mac_key[32] = {0};
    bool mac_key_ready = false;
    bool ok = false;

    PasskeyIntStateFile int_file;
    PasskeyIntStatePlain plain;
    bool have_int = false;
    if(passkey_int_read_file(&int_file)) {
        if(passkey_ensure_mac_key(mac_key, &mac_key_ready)) {
            have_int = passkey_int_unseal(&int_file, mac_key, &plain);
        }
        fido2_crypto_secure_zero(&int_file, sizeof(int_file));
    }

    if(!have_int) {
        if(rtc_epoch == 0 && rtc_tag == 0) {
            /* Fresh device initialization */
            state->generation = 1;
            state->counter_floor = 0;
            state->pin_set = false;
            state->pin_retries = FIDO2_PIN_RETRIES_MAX;
            state->pin_locked_out = false;
            state->uv_pin_set = false;
            state->uv_pin_retries = FIDO2_UV_PIN_RETRIES_MAX;
            state->uv_pin_locked_out = false;
            state->min_pin_length = FIDO2_MIN_PIN_LENGTH;
            state->always_uv = false;
            state->warning_seen = false;
            state->rollback_detected = false;
            state->initialized = true;
            ok = passkey_ensure_mac_key(mac_key, &mac_key_ready) &&
                 passkey_state_persist_raw_with_key(state, mac_key);
            goto cleanup;
        }
        /* RTC indicates prior store, but /int state is missing or tampered */
        state->generation = (rtc_epoch >> 12) & PASSKEY_GEN_MAX;
        state->uv_pin_retries = (uint8_t)((rtc_epoch >> 8) & 0x0FU);
        if(state->uv_pin_retries > FIDO2_UV_PIN_RETRIES_MAX) state->uv_pin_retries = 0;
        state->pin_retries = (uint8_t)((rtc_epoch >> 4) & 0x0FU);
        if(state->pin_retries > FIDO2_PIN_RETRIES_MAX) state->pin_retries = 0;
        state->pin_locked_out = (((rtc_epoch >> 3) & 0x1UL) != 0) || (state->pin_retries == 0);
        state->uv_pin_locked_out = (((rtc_epoch >> 2) & 0x1UL) != 0) ||
                                   (state->uv_pin_retries == 0);
        state->min_pin_length = FIDO2_MIN_PIN_LENGTH;
        state->rollback_detected = true;
        state->initialized = true;
        ok = true;
        goto cleanup;
    }

    bool legacy_state = (plain.state_v2_init < PASSKEY_STATE_VER_V3);
    state->generation = plain.generation;
    state->counter_floor = plain.counter_floor;
    state->pin_retries = plain.pin_retries;
    state->pin_locked_out = (plain.pin_locked_out != 0) || (plain.pin_retries == 0);
    if(plain.state_v2_init) {
        state->min_pin_length = plain.min_pin_length ? plain.min_pin_length : FIDO2_MIN_PIN_LENGTH;
        state->uv_pin_retries = plain.uv_pin_retries;
        state->uv_pin_locked_out = (plain.uv_pin_locked_out != 0) || (plain.uv_pin_retries == 0);
    } else {
        state->min_pin_length = FIDO2_MIN_PIN_LENGTH;
        state->uv_pin_retries = FIDO2_UV_PIN_RETRIES_MAX;
        state->uv_pin_locked_out = false;
    }
    if(!legacy_state) {
        state->pin_set = (plain.pin_set != 0);
        state->uv_pin_set = (plain.uv_pin_set != 0);
    } else {
        state->pin_set = false;
        state->uv_pin_set = false;
    }
    state->always_uv = (plain.always_uv != 0);
    state->warning_seen = (plain.warning_seen != 0);
    fido2_crypto_secure_zero(&plain, sizeof(plain));

    if(rtc_epoch == 0 && rtc_tag == 0) {
        /* Cold battery-pull / RTC reset: gracefully re-anchor RTC from enclave-sealed /int */
        if(legacy_state) {
            if(!passkey_state_persist_raw_with_key(state, mac_key)) goto cleanup;
        } else {
            uint32_t new_tag = 0;
            if(!passkey_rtc_compute_tag(state, mac_key, &new_tag)) goto cleanup;
            passkey_rtc_write(0, passkey_rtc_pack_epoch(state));
            passkey_rtc_write(1, new_tag);
        }
        state->rollback_detected = false;
        state->initialized = true;
        ok = true;
        goto cleanup;
    }

    uint32_t rtc_gen = (rtc_epoch >> 12) & PASSKEY_GEN_MAX;
    uint8_t rtc_uv_retries = (uint8_t)((rtc_epoch >> 8) & 0x0FU);
    uint8_t rtc_retries = (uint8_t)((rtc_epoch >> 4) & 0x0FU);
    bool rtc_locked = (((rtc_epoch >> 3) & 0x1UL) != 0) || (rtc_retries == 0);
    bool rtc_uv_locked = (((rtc_epoch >> 2) & 0x1UL) != 0) || (rtc_uv_retries == 0);

    if(state->generation < rtc_gen) {
        /* SD / /int state is older than MCU RTC anchor */
        state->generation = rtc_gen;
        state->pin_retries = rtc_retries;
        state->pin_locked_out = rtc_locked;
        state->uv_pin_retries = rtc_uv_retries;
        state->uv_pin_locked_out = rtc_uv_locked;
        state->rollback_detected = true;
        state->initialized = true;
        ok = true;
        goto cleanup;
    }

    if(state->generation == rtc_gen) {
        uint32_t expected_tag = 0;
        if(!passkey_rtc_compute_tag_ex(state, legacy_state, mac_key, &expected_tag) ||
           expected_tag != rtc_tag || state->pin_retries != rtc_retries ||
           state->pin_locked_out != rtc_locked || state->uv_pin_retries != rtc_uv_retries ||
           state->uv_pin_locked_out != rtc_uv_locked) {
            state->pin_retries = rtc_retries;
            state->pin_locked_out = rtc_locked;
            state->uv_pin_retries = rtc_uv_retries;
            state->uv_pin_locked_out = rtc_uv_locked;
            state->rollback_detected = true;
            state->initialized = true;
            ok = true;
            goto cleanup;
        }
        if(legacy_state) {
            /* Migrate verified V1/V2 state to V3 and re-anchor RTC tag */
            if(!passkey_state_persist_raw_with_key(state, mac_key)) goto cleanup;
        }
    } else {
        /* Enclave-sealed /int state is newer than RTC: sync RTC forward */
        if(legacy_state) {
            if(!passkey_state_persist_raw_with_key(state, mac_key)) goto cleanup;
        } else {
            uint32_t new_tag = 0;
            if(!passkey_rtc_compute_tag(state, mac_key, &new_tag)) goto cleanup;
            passkey_rtc_write(0, passkey_rtc_pack_epoch(state));
            passkey_rtc_write(1, new_tag);
        }
    }

    state->rollback_detected = false;
    state->initialized = true;
    ok = true;

cleanup:
    fido2_crypto_secure_zero(mac_key, sizeof(mac_key));
    return ok;
}

bool passkey_state_save(PasskeyStoreState* state) {
    if(!state) return false;
    if(state->generation < PASSKEY_GEN_MAX) {
        state->generation++;
    }
    return passkey_state_persist_raw(state);
}

bool passkey_state_reset(PasskeyStoreState* state) {
    if(!state) return false;
    if(state->generation < PASSKEY_GEN_MAX) {
        state->generation++;
    } else {
        state->generation = 1;
    }
    state->pin_set = false;
    state->pin_retries = FIDO2_PIN_RETRIES_MAX;
    state->pin_locked_out = false;
    state->uv_pin_set = false;
    state->uv_pin_retries = FIDO2_UV_PIN_RETRIES_MAX;
    state->uv_pin_locked_out = false;
    state->min_pin_length = FIDO2_MIN_PIN_LENGTH;
    state->always_uv = false;
    state->rollback_detected = false;
    state->initialized = true;
    return passkey_state_persist_raw(state);
}

bool passkey_store_find_by_id(
    const Fido2CredentialStore* store,
    const uint8_t* cred_id,
    size_t cred_id_len,
    size_t* out_index) {
    if(!store || !cred_id || cred_id_len != FIDO2_CREDENTIAL_ID_LEN) return false;
    for(size_t i = 0; i < store->count; i++) {
        if(store->entries[i].in_use && store->entries[i].credential_id_len == cred_id_len &&
           fido2_crypto_constant_time_equal(
               store->entries[i].credential_id, cred_id, cred_id_len)) {
            if(out_index) *out_index = i;
            return true;
        }
    }
    return false;
}

size_t passkey_store_find_by_rp_hash(
    const Fido2CredentialStore* store,
    const uint8_t rp_id_hash[32],
    uint16_t* out_indices,
    size_t max_out) {
    if(!store || !rp_id_hash || !out_indices || max_out == 0) return 0;
    size_t found = 0;
    for(size_t i = store->count; i > 0 && found < max_out; i--) {
        size_t idx = i - 1;
        if(store->entries[idx].in_use &&
           memcmp(store->entries[idx].rp_id_hash, rp_id_hash, 32) == 0) {
            out_indices[found++] = (uint16_t)idx;
        }
    }
    return found;
}
