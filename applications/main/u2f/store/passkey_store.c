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
#define PASSKEY_RECORD_MAX_IO  1024U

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

static void passkey_cred_id_to_filename(const uint8_t* id, size_t len, char out[80]) {
    static const char hex[] = "0123456789abcdef";
    size_t pos = 0;
    for(size_t i = 0; i < len && pos + 2 < 75; i++) {
        out[pos++] = hex[(id[i] >> 4) & 0x0F];
        out[pos++] = hex[id[i] & 0x0F];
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

bool passkey_store_read_file(
    const char* dir,
    const char* filename,
    uint8_t* buf,
    size_t capacity,
    size_t* out_len) {
    if(!dir || !filename || !buf || !out_len) return false;
    char path[192];
    snprintf(path, sizeof(path), "%s/%s", dir, filename);

#ifndef U2F_HOST_TEST
    Storage* storage = furi_record_open(RECORD_STORAGE);
    File* file = storage_file_alloc(storage);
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
        storage_file_close(file);
    }
    storage_file_free(file);
    furi_record_close(RECORD_STORAGE);
    return ok;
#else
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
    char path[192];
    snprintf(path, sizeof(path), "%s/%s", dir, filename);
#ifndef U2F_HOST_TEST
    Storage* storage = furi_record_open(RECORD_STORAGE);
    bool ok = storage_simply_remove(storage, path);
    furi_record_close(RECORD_STORAGE);
    return ok;
#else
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

static void
    passkey_index_from_record(const Fido2CredentialRecord* rec, Fido2CredentialIndexEntry* entry) {
    memset(entry, 0, sizeof(*entry));
    entry->in_use = rec->in_use;
    entry->resident_key = rec->resident_key;
    memcpy(entry->credential_id, rec->credential_id, rec->credential_id_len);
    entry->credential_id_len = (uint8_t)rec->credential_id_len;
    fido2_crypto_sha256((const uint8_t*)rec->rp_id, strlen(rec->rp_id), entry->rp_id_hash);
    strncpy(entry->rp_id, rec->rp_id, sizeof(entry->rp_id) - 1);
    strncpy(entry->user_name, rec->user_name, sizeof(entry->user_name) - 1);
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

#ifndef U2F_HOST_TEST
    Storage* storage = furi_record_open(RECORD_STORAGE);
    File* dir_file = storage_file_alloc(storage);
    FileInfo fileinfo;
    char name[128];
    if(storage_dir_open(dir_file, dir)) {
        while(store->count < FIDO2_MAX_CREDENTIALS &&
              storage_dir_read(dir_file, &fileinfo, name, sizeof(name))) {
            if(file_info_is_dir(&fileinfo) || !passkey_ends_with_pk(name)) continue;
            size_t flen = 0;
            if(passkey_store_read_file(dir, name, io, PASSKEY_RECORD_MAX_IO, &flen) &&
               passkey_decode_record(io, flen, rec)) {
                char expected[80];
                passkey_cred_id_to_filename(rec->credential_id, rec->credential_id_len, expected);
                if(strcmp(expected, name) == 0) {
                    passkey_index_from_record(rec, &store->entries[store->count++]);
                }
            }
        }
        storage_dir_close(dir_file);
    }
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
               passkey_decode_record(io, flen, rec)) {
                char expected[80];
                passkey_cred_id_to_filename(rec->credential_id, rec->credential_id_len, expected);
                if(strcmp(expected, ent->d_name) == 0) {
                    passkey_index_from_record(rec, &store->entries[store->count++]);
                }
            }
        }
        closedir(d);
    }
#endif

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

bool passkey_store_add(
    Fido2CredentialStore* store,
    const char* dir,
    const Fido2CredentialRecord* record) {
    if(!store || !dir || !record || !record->in_use || store->count >= FIDO2_MAX_CREDENTIALS) {
        return false;
    }

    uint8_t* io = malloc(PASSKEY_RECORD_MAX_IO);
    if(!io) return false;
    size_t io_len = 0;
    bool ok = passkey_encode_record(record, io, PASSKEY_RECORD_MAX_IO, &io_len);
    if(ok) {
        char fname[80];
        passkey_cred_id_to_filename(record->credential_id, record->credential_id_len, fname);
        ok = passkey_store_atomic_write(dir, fname, io, io_len);
    }
    fido2_crypto_secure_zero(io, PASSKEY_RECORD_MAX_IO);
    free(io);
    if(!ok) return false;

    passkey_index_from_record(record, &store->entries[store->count++]);
    return true;
}

bool passkey_store_load_by_index(
    const Fido2CredentialStore* store,
    const char* dir,
    size_t index,
    Fido2CredentialRecord* out_record) {
    if(!store || !dir || !out_record || index >= store->count) return false;
    const Fido2CredentialIndexEntry* entry = &store->entries[index];
    if(!entry->in_use) return false;

    char fname[80];
    passkey_cred_id_to_filename(entry->credential_id, entry->credential_id_len, fname);

    uint8_t* io = malloc(PASSKEY_RECORD_MAX_IO);
    if(!io) return false;
    size_t io_len = 0;
    bool ok = passkey_store_read_file(dir, fname, io, PASSKEY_RECORD_MAX_IO, &io_len) &&
              passkey_decode_record(io, io_len, out_record);
    fido2_crypto_secure_zero(io, PASSKEY_RECORD_MAX_IO);
    free(io);
    return ok;
}

bool passkey_store_delete_by_index(Fido2CredentialStore* store, const char* dir, size_t index) {
    if(!store || !dir || index >= store->count) return false;
    char fname[80];
    passkey_cred_id_to_filename(
        store->entries[index].credential_id, store->entries[index].credential_id_len, fname);
    passkey_store_remove_file(dir, fname);

    for(size_t i = index; i + 1 < store->count; i++) {
        store->entries[i] = store->entries[i + 1];
    }
    memset(&store->entries[store->count - 1], 0, sizeof(store->entries[0]));
    store->count--;
    return true;
}

bool passkey_store_delete_resident_for_user(
    Fido2CredentialStore* store,
    const char* dir,
    const char* rp_id,
    const uint8_t* user_id,
    size_t user_id_len) {
    if(!store || !dir || !rp_id) return false;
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
            if(strcmp(rec->rp_id, rp_id) == 0 && rec->user_id_len == user_id_len &&
               (user_id_len == 0 || memcmp(rec->user_id, user_id, user_id_len) == 0)) {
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
    while(store->count > 0) {
        passkey_store_delete_by_index(store, dir, store->count - 1);
    }
    passkey_store_remove_file(dir, "pin.dat");
    return true;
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
