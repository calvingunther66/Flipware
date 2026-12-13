/*
 * CTAP2 clientPIN (Protocols 1 & 2) implementation.
 * Adapted from ZeroFIDO (https://github.com/MinorGlitch/zerofido, commit 358ef94)
 * Copyright (C) 2026 Alex Stoyanov
 * Licensed under GPL-3.0-or-later.
 */

#include "pin.h"

#include <string.h>

#include "../store/passkey_store.h"
#include "cbor.h"
#include "crypto.h"

#define PIN_FILE_NAME     "pin.dat"
#define PIN_FILE_MAGIC    0x50494E32UL
#define UV_PIN_FILE_NAME  "uv_pin.dat"
#define UV_PIN_FILE_MAGIC 0x55565031UL
#define PIN_FILE_VERSION  1U

#define FIDO2_PIN_ALLOWED_PERMS \
    (FIDO2_PIN_PERM_MC | FIDO2_PIN_PERM_GA | FIDO2_PIN_PERM_CM | FIDO2_PIN_PERM_ACFG)

typedef struct {
    uint32_t magic;
    uint8_t pin_set;
    uint8_t pin_retries;
    uint8_t consecutive_mismatches;
    uint8_t reserved;
    uint8_t pin_hash[FIDO2_PIN_HASH_LEN];
    uint8_t pad[8];
} Fido2PinSeal;
_Static_assert(sizeof(Fido2PinSeal) == 32, "Fido2PinSeal must be 32 bytes");

typedef struct {
    uint32_t version;
    uint8_t iv[FIDO2_WRAP_IV_LEN];
    uint8_t sealed[sizeof(Fido2PinSeal)];
} Fido2PinFile;

enum {
    PinSubGetRetries = 0x01,
    PinSubGetKeyAgreement = 0x02,
    PinSubSetPin = 0x03,
    PinSubChangePin = 0x04,
    PinSubGetPinToken = 0x05,
    PinSubGetPinUvAuthTokenUsingUvWithPermissions = 0x06,
    PinSubGetPinUvAuthTokenUsingPinWithPermissions = 0x09,
};

static bool fido2_pin_save(const Fido2PinState* state, const char* store_dir) {
    Fido2PinSeal plain = {
        .magic = PIN_FILE_MAGIC,
        .pin_set = state->pin_set ? 1 : 0,
        .pin_retries = state->pin_retries,
        .consecutive_mismatches = state->consecutive_mismatches,
        .reserved = 0,
    };
    memcpy(plain.pin_hash, state->pin_hash, FIDO2_PIN_HASH_LEN);

    Fido2PinFile file = {.version = PIN_FILE_VERSION};
    fido2_crypto_random(file.iv, sizeof(file.iv));
    bool ok =
        fido2_crypto_enclave_seal(file.iv, (const uint8_t*)&plain, file.sealed, sizeof(plain));
    fido2_crypto_secure_zero(&plain, sizeof(plain));
    if(!ok) return false;

    ok = passkey_store_atomic_write(store_dir, PIN_FILE_NAME, (const uint8_t*)&file, sizeof(file));
    fido2_crypto_secure_zero(&file, sizeof(file));
    if(ok && state->store_state) {
        state->store_state->pin_set = state->pin_set;
        state->store_state->pin_retries = state->pin_retries;
        state->store_state->pin_locked_out = (state->pin_retries == 0);
        ok = passkey_state_save(state->store_state);
    }
    return ok;
}

static bool fido2_pin_load(Fido2PinState* state, const char* store_dir) {
    Fido2PinFile file;
    size_t got = 0;
    if(!passkey_store_read_file(store_dir, PIN_FILE_NAME, (uint8_t*)&file, sizeof(file), &got) ||
       got != sizeof(file) || file.version != PIN_FILE_VERSION) {
        return false;
    }

    Fido2PinSeal plain;
    bool ok = fido2_crypto_enclave_unseal(file.iv, file.sealed, (uint8_t*)&plain, sizeof(plain));
    fido2_crypto_secure_zero(&file, sizeof(file));
    if(!ok || plain.magic != PIN_FILE_MAGIC || plain.pin_retries > FIDO2_PIN_RETRIES_MAX) {
        fido2_crypto_secure_zero(&plain, sizeof(plain));
        return false;
    }

    state->pin_set = (plain.pin_set != 0);
    state->pin_retries = plain.pin_retries;
    state->consecutive_mismatches = plain.consecutive_mismatches;
    memcpy(state->pin_hash, plain.pin_hash, FIDO2_PIN_HASH_LEN);
    fido2_crypto_secure_zero(&plain, sizeof(plain));
    return true;
}

static bool fido2_uv_pin_save(const Fido2PinState* state, const char* store_dir) {
    Fido2PinSeal plain = {
        .magic = UV_PIN_FILE_MAGIC,
        .pin_set = state->uv_pin_set ? 1 : 0,
        .pin_retries = state->uv_pin_retries,
        .consecutive_mismatches = 0,
        .reserved = 0,
    };
    memcpy(plain.pin_hash, state->uv_pin_hash, FIDO2_PIN_HASH_LEN);

    Fido2PinFile file = {.version = PIN_FILE_VERSION};
    fido2_crypto_random(file.iv, sizeof(file.iv));
    bool ok =
        fido2_crypto_enclave_seal(file.iv, (const uint8_t*)&plain, file.sealed, sizeof(plain));
    fido2_crypto_secure_zero(&plain, sizeof(plain));
    if(!ok) return false;

    ok = passkey_store_atomic_write(
        store_dir, UV_PIN_FILE_NAME, (const uint8_t*)&file, sizeof(file));
    fido2_crypto_secure_zero(&file, sizeof(file));
    if(ok && state->store_state) {
        state->store_state->uv_pin_set = state->uv_pin_set;
        state->store_state->uv_pin_retries = state->uv_pin_retries;
        state->store_state->uv_pin_locked_out = (state->uv_pin_retries == 0);
        ok = passkey_state_save(state->store_state);
    }
    return ok;
}

static bool fido2_uv_pin_load(Fido2PinState* state, const char* store_dir) {
    Fido2PinFile file;
    size_t got = 0;
    if(!passkey_store_read_file(store_dir, UV_PIN_FILE_NAME, (uint8_t*)&file, sizeof(file), &got) ||
       got != sizeof(file) || file.version != PIN_FILE_VERSION) {
        return false;
    }

    Fido2PinSeal plain;
    bool ok = fido2_crypto_enclave_unseal(file.iv, file.sealed, (uint8_t*)&plain, sizeof(plain));
    fido2_crypto_secure_zero(&file, sizeof(file));
    if(!ok || plain.magic != UV_PIN_FILE_MAGIC || plain.pin_retries > FIDO2_UV_PIN_RETRIES_MAX) {
        fido2_crypto_secure_zero(&plain, sizeof(plain));
        return false;
    }

    state->uv_pin_set = (plain.pin_set != 0);
    state->uv_pin_retries = plain.pin_retries;
    memcpy(state->uv_pin_hash, plain.pin_hash, FIDO2_PIN_HASH_LEN);
    fido2_crypto_secure_zero(&plain, sizeof(plain));
    return true;
}

static bool fido2_pin_regen_key_agreement(Fido2PinState* state) {
    return fido2_crypto_p256_generate_keypair(
        state->key_agreement.private_key,
        state->key_agreement.public_x,
        state->key_agreement.public_y);
}

bool fido2_pin_init_with_state(
    Fido2PinState* state,
    const char* store_dir,
    PasskeyStoreState* store_state) {
    if(!state || !store_dir) return false;
    memset(state, 0, sizeof(*state));
    state->store_state = store_state;
    if(!fido2_crypto_enclave_ensure()) return false;

    bool backfill_state = false;

    if(!fido2_pin_load(state, store_dir)) {
        state->pin_retries = FIDO2_PIN_RETRIES_MAX;
        state->consecutive_mismatches = 0;
        if(store_state && store_state->pin_set) {
            state->pin_set = true;
            store_state->rollback_detected = true;
        } else {
            state->pin_set = false;
        }
    } else {
        /* Power-on/app-start clears auth_blocked */
        state->consecutive_mismatches = 0;
        if(store_state) {
            if(store_state->pin_set && !state->pin_set) {
                state->pin_set = true;
                store_state->rollback_detected = true;
            } else if(state->pin_set && !store_state->pin_set) {
                store_state->pin_set = true;
                backfill_state = true;
            }
        }
    }
    if(store_state) {
        if(store_state->pin_locked_out || store_state->pin_retries == 0) {
            state->pin_retries = 0;
        } else if(state->pin_retries > store_state->pin_retries) {
            /* Never allow an older pin.dat on SD to restore PIN retries */
            state->pin_retries = store_state->pin_retries;
        }
    }
    if(!fido2_uv_pin_load(state, store_dir)) {
        state->uv_pin_retries = FIDO2_UV_PIN_RETRIES_MAX;
        if(store_state && store_state->uv_pin_set) {
            state->uv_pin_set = true;
            store_state->rollback_detected = true;
        } else {
            state->uv_pin_set = false;
        }
    } else if(store_state) {
        if(store_state->uv_pin_set && !state->uv_pin_set) {
            state->uv_pin_set = true;
            store_state->rollback_detected = true;
        } else if(state->uv_pin_set && !store_state->uv_pin_set) {
            store_state->uv_pin_set = true;
            backfill_state = true;
        }
    }
    if(store_state) {
        if(store_state->uv_pin_locked_out || store_state->uv_pin_retries == 0) {
            state->uv_pin_retries = 0;
        } else if(state->uv_pin_retries > store_state->uv_pin_retries) {
            state->uv_pin_retries = store_state->uv_pin_retries;
        }
        if(backfill_state && !store_state->rollback_detected) {
            if(!passkey_state_save(store_state)) return false;
        }
    }
    state->auth_blocked = false;
    return fido2_pin_regen_key_agreement(state);
}

bool fido2_pin_init(Fido2PinState* state, const char* store_dir) {
    return fido2_pin_init_with_state(state, store_dir, NULL);
}

void fido2_pin_set_uv_callback(Fido2PinState* state, Fido2UvPromptFn uv_prompt_fn, void* ctx) {
    if(!state) return;
    state->uv_prompt_fn = uv_prompt_fn;
    state->uv_prompt_ctx = ctx;
}

void fido2_pin_reset_runtime(Fido2PinState* state) {
    if(!state) return;
    fido2_crypto_secure_zero(state->pin_token, sizeof(state->pin_token));
    state->pin_token_active = false;
    state->auth_blocked = false;
    state->consecutive_mismatches = 0;
    fido2_pin_regen_key_agreement(state);
}

bool fido2_pin_is_set(const Fido2PinState* state) {
    return state && state->pin_set;
}

uint8_t fido2_pin_get_retries(const Fido2PinState* state) {
    return state ? state->pin_retries : 0;
}

bool fido2_uv_pin_is_set(const Fido2PinState* state) {
    return state && state->uv_pin_set;
}

bool fido2_uv_pin_is_ready(const Fido2PinState* state) {
    return state && state->uv_pin_set && state->uv_pin_retries > 0 &&
           (!state->store_state || !state->store_state->uv_pin_locked_out);
}

uint8_t fido2_uv_pin_get_retries(const Fido2PinState* state) {
    return state ? state->uv_pin_retries : 0;
}

static bool fido2_uv_pin_valid_seq(const char* seq, size_t len) {
    if(!seq || len < FIDO2_UV_PIN_MIN_LENGTH || len > FIDO2_UV_PIN_MAX_LENGTH) return false;
    for(size_t i = 0; i < len; i++) {
        char c = seq[i];
        if(c != 'U' && c != 'D' && c != 'L' && c != 'R' && c != 'O') return false;
    }
    return true;
}

static uint8_t fido2_pin_min_len(const Fido2PinState* state) {
    if(state && state->store_state && state->store_state->min_pin_length >= FIDO2_MIN_PIN_LENGTH) {
        return state->store_state->min_pin_length;
    }
    return FIDO2_MIN_PIN_LENGTH;
}

static bool fido2_pin_valid_length(const Fido2PinState* state, const uint8_t* pin, size_t len) {
    return pin && len >= fido2_pin_min_len(state) && len <= FIDO2_MAX_PIN_LENGTH;
}

static void
    fido2_pin_hash_compute(const uint8_t* pin, size_t len, uint8_t out[FIDO2_PIN_HASH_LEN]) {
    uint8_t digest[32];
    fido2_crypto_sha256(pin, len, digest);
    memcpy(out, digest, FIDO2_PIN_HASH_LEN);
    fido2_crypto_secure_zero(digest, sizeof(digest));
}

uint8_t fido2_uv_pin_set(Fido2PinState* state, const char* store_dir, const char* seq) {
    if(!state || !store_dir || !seq) return FIDO2_ERR_INVALID_PARAMETER;
    if(state->store_state &&
       (state->store_state->uv_pin_locked_out || state->uv_pin_retries == 0)) {
        return FIDO2_ERR_UV_BLOCKED;
    }
    size_t len = strlen(seq);
    if(!fido2_uv_pin_valid_seq(seq, len)) return FIDO2_ERR_PIN_POLICY_VIOLATION;

    /* Domain-separated hash for D-pad UV PIN */
    uint8_t buf[16];
    memcpy(buf, "UVDPAD:", 7);
    memcpy(buf + 7, seq, len);
    fido2_pin_hash_compute(buf, 7 + len, state->uv_pin_hash);
    fido2_crypto_secure_zero(buf, sizeof(buf));

    state->uv_pin_set = true;
    state->uv_pin_retries = FIDO2_UV_PIN_RETRIES_MAX;
    return fido2_uv_pin_save(state, store_dir) ? FIDO2_OK : FIDO2_ERR_OTHER;
}

bool fido2_uv_pin_clear(Fido2PinState* state, const char* store_dir) {
    if(!state || !store_dir) return false;
    if(state->store_state) {
        state->store_state->uv_pin_set = false;
        if(!passkey_state_save(state->store_state)) return false;
    }
    state->uv_pin_set = false;
    fido2_crypto_secure_zero(state->uv_pin_hash, sizeof(state->uv_pin_hash));
    state->pin_token_active = false;
    passkey_store_remove_file(store_dir, UV_PIN_FILE_NAME);
    return true;
}

uint8_t fido2_uv_pin_verify(Fido2PinState* state, const char* store_dir, const char* seq) {
    if(!state || !store_dir || !seq) return FIDO2_ERR_INVALID_PARAMETER;
    if(!state->uv_pin_set) return FIDO2_ERR_NOT_ALLOWED;
    if(state->uv_pin_retries == 0 ||
       (state->store_state && state->store_state->uv_pin_locked_out)) {
        return FIDO2_ERR_UV_BLOCKED;
    }
    size_t len = strlen(seq);
    if(!fido2_uv_pin_valid_seq(seq, len)) {
        if(state->uv_pin_retries > 0) state->uv_pin_retries--;
        fido2_uv_pin_save(state, store_dir);
        return (state->uv_pin_retries == 0) ? FIDO2_ERR_UV_BLOCKED : FIDO2_ERR_UV_INVALID;
    }

    uint8_t buf[16];
    uint8_t candidate[FIDO2_PIN_HASH_LEN];
    memcpy(buf, "UVDPAD:", 7);
    memcpy(buf + 7, seq, len);
    fido2_pin_hash_compute(buf, 7 + len, candidate);
    fido2_crypto_secure_zero(buf, sizeof(buf));

    bool match =
        fido2_crypto_constant_time_equal(candidate, state->uv_pin_hash, FIDO2_PIN_HASH_LEN);
    fido2_crypto_secure_zero(candidate, sizeof(candidate));

    if(match) {
        state->uv_pin_retries = FIDO2_UV_PIN_RETRIES_MAX;
        fido2_uv_pin_save(state, store_dir);
        return FIDO2_OK;
    }

    if(state->uv_pin_retries > 0) state->uv_pin_retries--;
    fido2_uv_pin_save(state, store_dir);
    return (state->uv_pin_retries == 0) ? FIDO2_ERR_UV_BLOCKED : FIDO2_ERR_UV_INVALID;
}

uint8_t fido2_pin_set_plaintext(Fido2PinState* state, const char* store_dir, const char* pin) {
    if(!state || !store_dir || !pin) return FIDO2_ERR_INVALID_PARAMETER;
    if(state->store_state && (state->store_state->pin_locked_out || state->pin_retries == 0)) {
        return FIDO2_ERR_PIN_BLOCKED;
    }
    size_t len = strlen(pin);
    if(!fido2_pin_valid_length(state, (const uint8_t*)pin, len)) {
        return FIDO2_ERR_PIN_POLICY_VIOLATION;
    }
    fido2_pin_hash_compute((const uint8_t*)pin, len, state->pin_hash);
    state->pin_set = true;
    state->pin_retries = FIDO2_PIN_RETRIES_MAX;
    state->consecutive_mismatches = 0;
    state->auth_blocked = false;
    state->pin_token_active = false;
    return fido2_pin_save(state, store_dir) ? FIDO2_OK : FIDO2_ERR_OTHER;
}

uint8_t fido2_pin_verify_plaintext(Fido2PinState* state, const char* store_dir, const char* pin) {
    if(!state || !store_dir || !pin) return FIDO2_ERR_INVALID_PARAMETER;
    if(!state->pin_set) return FIDO2_ERR_PIN_NOT_SET;
    if(state->pin_retries == 0) return FIDO2_ERR_PIN_BLOCKED;
    if(state->auth_blocked) return FIDO2_ERR_PIN_AUTH_BLOCKED;

    uint8_t candidate[FIDO2_PIN_HASH_LEN];
    fido2_pin_hash_compute((const uint8_t*)pin, strlen(pin), candidate);
    bool match = fido2_crypto_constant_time_equal(candidate, state->pin_hash, FIDO2_PIN_HASH_LEN);
    fido2_crypto_secure_zero(candidate, sizeof(candidate));

    if(match) {
        state->pin_retries = FIDO2_PIN_RETRIES_MAX;
        state->consecutive_mismatches = 0;
        fido2_pin_save(state, store_dir);
        return FIDO2_OK;
    }

    if(state->pin_retries > 0) state->pin_retries--;
    state->consecutive_mismatches++;
    fido2_pin_save(state, store_dir);
    fido2_pin_regen_key_agreement(state);

    if(state->pin_retries == 0) return FIDO2_ERR_PIN_BLOCKED;
    if(state->consecutive_mismatches >= 3) {
        state->auth_blocked = true;
        return FIDO2_ERR_PIN_AUTH_BLOCKED;
    }
    return FIDO2_ERR_PIN_INVALID;
}

bool fido2_pin_derive_protocol_keys(
    const Fido2PinState* state,
    uint64_t protocol,
    const uint8_t peer_x[FIDO2_PUBLIC_KEY_LEN],
    const uint8_t peer_y[FIDO2_PUBLIC_KEY_LEN],
    uint8_t aes_key[32],
    uint8_t hmac_key[32]) {
    uint8_t raw_z[32];
    if(!fido2_crypto_p256_ecdh_raw(&state->key_agreement, peer_x, peer_y, raw_z)) {
        return false;
    }

    bool ok = false;
    if(protocol == FIDO2_PIN_PROTOCOL_V1) {
        fido2_crypto_sha256(raw_z, sizeof(raw_z), aes_key);
        memcpy(hmac_key, aes_key, 32);
        ok = true;
    } else if(protocol == FIDO2_PIN_PROTOCOL_V2) {
        static const char hmac_info[] = "CTAP2 HMAC key";
        static const char aes_info[] = "CTAP2 AES key";
        ok = fido2_crypto_hkdf_sha256(
                 NULL,
                 0,
                 raw_z,
                 sizeof(raw_z),
                 (const uint8_t*)hmac_info,
                 sizeof(hmac_info) - 1,
                 hmac_key) &&
             fido2_crypto_hkdf_sha256(
                 NULL,
                 0,
                 raw_z,
                 sizeof(raw_z),
                 (const uint8_t*)aes_info,
                 sizeof(aes_info) - 1,
                 aes_key);
    }

    fido2_crypto_secure_zero(raw_z, sizeof(raw_z));
    return ok;
}

bool fido2_pin_decrypt_with_protocol(
    uint64_t protocol,
    const uint8_t aes_key[32],
    const uint8_t* enc,
    size_t enc_len,
    uint8_t* plain,
    size_t plain_capacity,
    size_t* plain_len) {
    if(!aes_key || !enc || !plain || !plain_len) return false;
    if(protocol == FIDO2_PIN_PROTOCOL_V1) {
        if(enc_len == 0 || (enc_len % 16U) != 0 || enc_len > plain_capacity) return false;
        uint8_t zero_iv[16] = {0};
        if(!fido2_crypto_aes256_cbc_decrypt(aes_key, zero_iv, enc, plain, enc_len)) return false;
        *plain_len = enc_len;
        return true;
    } else if(protocol == FIDO2_PIN_PROTOCOL_V2) {
        if(enc_len <= FIDO2_PIN_IV_LEN || ((enc_len - FIDO2_PIN_IV_LEN) % 16U) != 0) return false;
        const uint8_t* iv = enc;
        const uint8_t* ct = enc + FIDO2_PIN_IV_LEN;
        size_t ct_len = enc_len - FIDO2_PIN_IV_LEN;
        if(ct_len > plain_capacity) return false;
        if(!fido2_crypto_aes256_cbc_decrypt(aes_key, iv, ct, plain, ct_len)) return false;
        *plain_len = ct_len;
        return true;
    }
    return false;
}

bool fido2_pin_encrypt_with_protocol(
    uint64_t protocol,
    const uint8_t aes_key[32],
    const uint8_t* plain,
    size_t plain_len,
    uint8_t* enc,
    size_t enc_capacity,
    size_t* enc_len) {
    if(!aes_key || !plain || !enc || !enc_len || plain_len == 0 || (plain_len % 16U) != 0)
        return false;
    if(protocol == FIDO2_PIN_PROTOCOL_V1) {
        if(enc_capacity < plain_len) return false;
        uint8_t zero_iv[16] = {0};
        if(!fido2_crypto_aes256_cbc_encrypt(aes_key, zero_iv, plain, enc, plain_len)) return false;
        *enc_len = plain_len;
        return true;
    } else if(protocol == FIDO2_PIN_PROTOCOL_V2) {
        if(enc_capacity < FIDO2_PIN_IV_LEN + plain_len) return false;
        fido2_crypto_random(enc, FIDO2_PIN_IV_LEN);
        if(!fido2_crypto_aes256_cbc_encrypt(aes_key, enc, plain, enc + FIDO2_PIN_IV_LEN, plain_len))
            return false;
        *enc_len = FIDO2_PIN_IV_LEN + plain_len;
        return true;
    }
    return false;
}

static bool fido2_pin_check_mac(
    uint64_t protocol,
    const uint8_t hmac_key[32],
    const uint8_t* first,
    size_t first_len,
    const uint8_t* second,
    size_t second_len,
    const uint8_t* mac,
    size_t mac_len) {
    size_t expected_len = (protocol == FIDO2_PIN_PROTOCOL_V1) ? 16U : 32U;
    if(mac_len != expected_len) return false;
    uint8_t full[32];
    if(!fido2_crypto_hmac_sha256_parts(hmac_key, 32, first, first_len, second, second_len, full)) {
        return false;
    }
    bool ok = fido2_crypto_constant_time_equal(full, mac, expected_len);
    fido2_crypto_secure_zero(full, sizeof(full));
    return ok;
}

static bool fido2_pin_parse_cose_key(
    Fido2CborCursor* cur,
    uint8_t out_x[FIDO2_PUBLIC_KEY_LEN],
    uint8_t out_y[FIDO2_PUBLIC_KEY_LEN]) {
    size_t pairs = 0;
    if(!fido2_cbor_read_map_start(cur, &pairs)) return false;
    bool has_x = false;
    bool has_y = false;
    bool valid_kty = false;
    bool valid_crv = false;
    for(size_t i = 0; i < pairs; i++) {
        int64_t key = 0;
        if(!fido2_cbor_read_int(cur, &key)) return false;
        if(key == 1) {
            int64_t kty = 0;
            if(!fido2_cbor_read_int(cur, &kty)) return false;
            valid_kty = (kty == 2);
        } else if(key == -1) {
            int64_t crv = 0;
            if(!fido2_cbor_read_int(cur, &crv)) return false;
            valid_crv = (crv == 1);
        } else if(key == -2) {
            const uint8_t* p = NULL;
            size_t n = 0;
            if(!fido2_cbor_read_bytes_ptr(cur, &p, &n) || n != FIDO2_PUBLIC_KEY_LEN) return false;
            memcpy(out_x, p, FIDO2_PUBLIC_KEY_LEN);
            has_x = true;
        } else if(key == -3) {
            const uint8_t* p = NULL;
            size_t n = 0;
            if(!fido2_cbor_read_bytes_ptr(cur, &p, &n) || n != FIDO2_PUBLIC_KEY_LEN) return false;
            memcpy(out_y, p, FIDO2_PUBLIC_KEY_LEN);
            has_y = true;
        } else {
            if(!fido2_cbor_skip(cur)) return false;
        }
    }
    return valid_kty && valid_crv && has_x && has_y;
}

static bool fido2_pin_extract_padded_pin(
    const Fido2PinState* state,
    const uint8_t* block,
    size_t block_len,
    size_t* out_len) {
    if(block_len < 64U) return false;
    size_t len = 0;
    while(len < block_len && block[len] != 0) {
        len++;
    }
    if(len == block_len) return false;
    for(size_t i = len; i < block_len; i++) {
        if(block[i] != 0) return false;
    }
    if(!fido2_pin_valid_length(state, block, len)) return false;
    *out_len = len;
    return true;
}

uint8_t fido2_pin_handle_command(
    Fido2PinState* state,
    const char* store_dir,
    uint32_t now_ms,
    const uint8_t* req,
    size_t req_len,
    uint8_t* out,
    size_t out_capacity,
    size_t* out_len) {
    if(!state || !store_dir || !req || !out || !out_len) return FIDO2_ERR_INVALID_PARAMETER;
    *out_len = 0;

    Fido2CborCursor cur;
    fido2_cbor_cursor_init(&cur, req, req_len);
    size_t pairs = 0;
    if(!fido2_cbor_read_map_start(&cur, &pairs)) return FIDO2_ERR_INVALID_CBOR;

    bool has_proto = false;
    uint64_t proto = 0;
    bool has_sub = false;
    uint64_t sub = 0;
    bool has_key_agree = false;
    uint8_t peer_x[FIDO2_PUBLIC_KEY_LEN] = {0};
    uint8_t peer_y[FIDO2_PUBLIC_KEY_LEN] = {0};
    const uint8_t* pin_auth = NULL;
    size_t pin_auth_len = 0;
    const uint8_t* new_pin_enc = NULL;
    size_t new_pin_enc_len = 0;
    const uint8_t* pin_hash_enc = NULL;
    size_t pin_hash_enc_len = 0;
    bool has_perms = false;
    uint64_t perms = 0;
    bool has_rp_id = false;
    char rp_id[FIDO2_MAX_RP_ID_LEN] = {0};

    for(size_t i = 0; i < pairs; i++) {
        uint64_t key = 0;
        if(!fido2_cbor_read_uint(&cur, &key)) return FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
        switch(key) {
        case 0x01:
            if(!fido2_cbor_read_uint(&cur, &proto)) return FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
            has_proto = true;
            break;
        case 0x02:
            if(!fido2_cbor_read_uint(&cur, &sub)) return FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
            has_sub = true;
            break;
        case 0x03:
            if(!fido2_pin_parse_cose_key(&cur, peer_x, peer_y)) return FIDO2_ERR_INVALID_PARAMETER;
            has_key_agree = true;
            break;
        case 0x04:
            if(!fido2_cbor_read_bytes_ptr(&cur, &pin_auth, &pin_auth_len))
                return FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
            break;
        case 0x05:
            if(!fido2_cbor_read_bytes_ptr(&cur, &new_pin_enc, &new_pin_enc_len))
                return FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
            break;
        case 0x06:
            if(!fido2_cbor_read_bytes_ptr(&cur, &pin_hash_enc, &pin_hash_enc_len))
                return FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
            break;
        case 0x09:
            if(!fido2_cbor_read_uint(&cur, &perms)) return FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
            has_perms = true;
            break;
        case 0x0A: {
            const uint8_t* p = NULL;
            size_t n = 0;
            if(!fido2_cbor_read_text_ptr(&cur, &p, &n)) return FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
            if(n == 0 || n >= sizeof(rp_id)) return FIDO2_ERR_INVALID_PARAMETER;
            memcpy(rp_id, p, n);
            rp_id[n] = '\0';
            has_rp_id = true;
            break;
        }
        default:
            if(!fido2_cbor_skip(&cur)) return FIDO2_ERR_INVALID_CBOR;
            break;
        }
    }
    if(cur.ptr != cur.end) return FIDO2_ERR_INVALID_CBOR;
    if(!has_sub) return FIDO2_ERR_MISSING_PARAMETER;
    if(!has_proto || (proto != FIDO2_PIN_PROTOCOL_V1 && proto != FIDO2_PIN_PROTOCOL_V2)) {
        return FIDO2_ERR_INVALID_PARAMETER;
    }

    Fido2CborEncoder enc;
    if(!fido2_cbor_encoder_init(&enc, out, out_capacity)) return FIDO2_ERR_OTHER;

    switch(sub) {
    case PinSubGetRetries: {
        if(!fido2_cbor_encode_map(&enc, 1) || !fido2_cbor_encode_uint(&enc, 0x03) ||
           !fido2_cbor_encode_uint(&enc, state->pin_retries)) {
            return FIDO2_ERR_OTHER;
        }
        *out_len = fido2_cbor_encoder_size(&enc);
        return FIDO2_OK;
    }
    case PinSubGetKeyAgreement: {
        if(!fido2_cbor_encode_map(&enc, 1) || !fido2_cbor_encode_uint(&enc, 0x01) ||
           !fido2_cbor_encode_p256_cose_key(
               &enc,
               -25,
               state->key_agreement.public_x,
               FIDO2_PUBLIC_KEY_LEN,
               state->key_agreement.public_y,
               FIDO2_PUBLIC_KEY_LEN)) {
            return FIDO2_ERR_OTHER;
        }
        *out_len = fido2_cbor_encoder_size(&enc);
        return FIDO2_OK;
    }
    case PinSubSetPin: {
        if(state->store_state && (state->store_state->pin_locked_out || state->pin_retries == 0)) {
            return FIDO2_ERR_PIN_BLOCKED;
        }
        if(state->pin_set) return FIDO2_ERR_NOT_ALLOWED;
        if(!has_key_agree || !pin_auth || !new_pin_enc) return FIDO2_ERR_MISSING_PARAMETER;

        uint8_t aes_key[32], hmac_key[32];
        if(!fido2_pin_derive_protocol_keys(state, proto, peer_x, peer_y, aes_key, hmac_key)) {
            return FIDO2_ERR_INVALID_PARAMETER;
        }

        bool mac_ok = fido2_pin_check_mac(
            proto, hmac_key, new_pin_enc, new_pin_enc_len, NULL, 0, pin_auth, pin_auth_len);
        uint8_t plain[80] = {0};
        size_t plain_len = 0;
        bool dec_ok =
            mac_ok && new_pin_enc_len <= sizeof(plain) &&
            fido2_pin_decrypt_with_protocol(
                proto, aes_key, new_pin_enc, new_pin_enc_len, plain, sizeof(plain), &plain_len);
        fido2_crypto_secure_zero(aes_key, sizeof(aes_key));
        fido2_crypto_secure_zero(hmac_key, sizeof(hmac_key));

        if(!mac_ok) {
            fido2_crypto_secure_zero(plain, sizeof(plain));
            return FIDO2_ERR_PIN_AUTH_INVALID;
        }
        size_t pin_len = 0;
        if(!dec_ok || !fido2_pin_extract_padded_pin(state, plain, plain_len, &pin_len)) {
            fido2_crypto_secure_zero(plain, sizeof(plain));
            return FIDO2_ERR_PIN_POLICY_VIOLATION;
        }

        fido2_pin_hash_compute(plain, pin_len, state->pin_hash);
        fido2_crypto_secure_zero(plain, sizeof(plain));
        state->pin_set = true;
        state->pin_retries = FIDO2_PIN_RETRIES_MAX;
        state->consecutive_mismatches = 0;
        state->auth_blocked = false;
        return fido2_pin_save(state, store_dir) ? FIDO2_OK : FIDO2_ERR_OTHER;
    }
    case PinSubChangePin: {
        if(!state->pin_set) return FIDO2_ERR_PIN_NOT_SET;
        if(state->pin_retries == 0) return FIDO2_ERR_PIN_BLOCKED;
        if(state->auth_blocked) return FIDO2_ERR_PIN_AUTH_BLOCKED;
        if(!has_key_agree || !pin_auth || !new_pin_enc || !pin_hash_enc) {
            return FIDO2_ERR_MISSING_PARAMETER;
        }

        uint8_t aes_key[32], hmac_key[32];
        if(!fido2_pin_derive_protocol_keys(state, proto, peer_x, peer_y, aes_key, hmac_key)) {
            return FIDO2_ERR_INVALID_PARAMETER;
        }

        bool mac_ok = fido2_pin_check_mac(
            proto,
            hmac_key,
            new_pin_enc,
            new_pin_enc_len,
            pin_hash_enc,
            pin_hash_enc_len,
            pin_auth,
            pin_auth_len);
        uint8_t dec_hash[32] = {0};
        size_t dec_hash_len = 0;
        uint8_t dec_new[80] = {0};
        size_t dec_new_len = 0;
        bool dec_ok = mac_ok && pin_hash_enc_len <= sizeof(dec_hash) &&
                      new_pin_enc_len <= sizeof(dec_new) &&
                      fido2_pin_decrypt_with_protocol(
                          proto,
                          aes_key,
                          pin_hash_enc,
                          pin_hash_enc_len,
                          dec_hash,
                          sizeof(dec_hash),
                          &dec_hash_len) &&
                      fido2_pin_decrypt_with_protocol(
                          proto,
                          aes_key,
                          new_pin_enc,
                          new_pin_enc_len,
                          dec_new,
                          sizeof(dec_new),
                          &dec_new_len);
        fido2_crypto_secure_zero(aes_key, sizeof(aes_key));
        fido2_crypto_secure_zero(hmac_key, sizeof(hmac_key));

        if(!mac_ok) {
            fido2_crypto_secure_zero(dec_hash, sizeof(dec_hash));
            fido2_crypto_secure_zero(dec_new, sizeof(dec_new));
            return FIDO2_ERR_PIN_AUTH_INVALID;
        }
        if(!dec_ok || dec_hash_len != FIDO2_PIN_HASH_LEN) {
            fido2_crypto_secure_zero(dec_hash, sizeof(dec_hash));
            fido2_crypto_secure_zero(dec_new, sizeof(dec_new));
            return FIDO2_ERR_INVALID_PARAMETER;
        }

        bool match =
            fido2_crypto_constant_time_equal(dec_hash, state->pin_hash, FIDO2_PIN_HASH_LEN);
        fido2_crypto_secure_zero(dec_hash, sizeof(dec_hash));
        if(!match) {
            fido2_crypto_secure_zero(dec_new, sizeof(dec_new));
            if(state->pin_retries > 0) state->pin_retries--;
            state->consecutive_mismatches++;
            fido2_pin_save(state, store_dir);
            fido2_pin_regen_key_agreement(state);
            if(state->pin_retries == 0) return FIDO2_ERR_PIN_BLOCKED;
            if(state->consecutive_mismatches >= 3) {
                state->auth_blocked = true;
                return FIDO2_ERR_PIN_AUTH_BLOCKED;
            }
            return FIDO2_ERR_PIN_INVALID;
        }

        size_t new_len = 0;
        if(!fido2_pin_extract_padded_pin(state, dec_new, dec_new_len, &new_len)) {
            fido2_crypto_secure_zero(dec_new, sizeof(dec_new));
            return FIDO2_ERR_PIN_POLICY_VIOLATION;
        }

        fido2_pin_hash_compute(dec_new, new_len, state->pin_hash);
        fido2_crypto_secure_zero(dec_new, sizeof(dec_new));
        state->pin_retries = FIDO2_PIN_RETRIES_MAX;
        state->consecutive_mismatches = 0;
        state->auth_blocked = false;
        state->pin_token_active = false;
        return fido2_pin_save(state, store_dir) ? FIDO2_OK : FIDO2_ERR_OTHER;
    }
    case PinSubGetPinUvAuthTokenUsingUvWithPermissions: {
        if(!state->uv_pin_set) return FIDO2_ERR_NOT_ALLOWED;
        if(state->uv_pin_retries == 0 ||
           (state->store_state && state->store_state->uv_pin_locked_out)) {
            return FIDO2_ERR_UV_BLOCKED;
        }
        if(!has_key_agree || !has_perms) return FIDO2_ERR_MISSING_PARAMETER;
        if(perms == 0) return FIDO2_ERR_INVALID_PARAMETER;
        if((perms & ~FIDO2_PIN_ALLOWED_PERMS) != 0) {
            return FIDO2_ERR_UNAUTHORIZED_PERMISSION;
        }
        uint8_t aes_key[32], hmac_key[32];
        if(!fido2_pin_derive_protocol_keys(state, proto, peer_x, peer_y, aes_key, hmac_key)) {
            return FIDO2_ERR_INVALID_PARAMETER;
        }
        fido2_crypto_secure_zero(hmac_key, sizeof(hmac_key));

        uint8_t uv_res = state->uv_prompt_fn ?
                             state->uv_prompt_fn(has_rp_id ? rp_id : "", state->uv_prompt_ctx) :
                             FIDO2_ERR_OPERATION_DENIED;
        if(uv_res != FIDO2_OK) {
            fido2_crypto_secure_zero(aes_key, sizeof(aes_key));
            return uv_res;
        }

        fido2_crypto_random(state->pin_token, FIDO2_PIN_TOKEN_LEN);
        state->pin_token_active = true;
        state->pin_token_issued_ms = now_ms;
        state->pin_token_permissions = perms;
        state->pin_token_rp_set = has_rp_id;
        if(state->pin_token_rp_set) {
            fido2_crypto_sha256((const uint8_t*)rp_id, strlen(rp_id), state->pin_token_rp_hash);
        }

        uint8_t enc_token[FIDO2_PIN_TOKEN_LEN + FIDO2_PIN_IV_LEN];
        size_t enc_token_len = 0;
        bool enc_ok = fido2_pin_encrypt_with_protocol(
            proto,
            aes_key,
            state->pin_token,
            FIDO2_PIN_TOKEN_LEN,
            enc_token,
            sizeof(enc_token),
            &enc_token_len);
        fido2_crypto_secure_zero(aes_key, sizeof(aes_key));
        if(!enc_ok) return FIDO2_ERR_OTHER;

        if(!fido2_cbor_encode_map(&enc, 1) || !fido2_cbor_encode_uint(&enc, 0x02) ||
           !fido2_cbor_encode_bytes(&enc, enc_token, enc_token_len)) {
            return FIDO2_ERR_OTHER;
        }
        *out_len = fido2_cbor_encoder_size(&enc);
        return FIDO2_OK;
    }
    case PinSubGetPinToken:
    case PinSubGetPinUvAuthTokenUsingPinWithPermissions: {
        if(!state->pin_set) return FIDO2_ERR_PIN_NOT_SET;
        if(state->pin_retries == 0) return FIDO2_ERR_PIN_BLOCKED;
        if(state->auth_blocked) return FIDO2_ERR_PIN_AUTH_BLOCKED;
        if(!has_key_agree || !pin_hash_enc) return FIDO2_ERR_MISSING_PARAMETER;

        if(sub == PinSubGetPinUvAuthTokenUsingPinWithPermissions) {
            if(!has_perms || perms == 0) return FIDO2_ERR_INVALID_PARAMETER;
            if((perms & ~FIDO2_PIN_ALLOWED_PERMS) != 0) {
                return FIDO2_ERR_UNAUTHORIZED_PERMISSION;
            }
        }

        uint8_t aes_key[32], hmac_key[32];
        if(!fido2_pin_derive_protocol_keys(state, proto, peer_x, peer_y, aes_key, hmac_key)) {
            return FIDO2_ERR_INVALID_PARAMETER;
        }

        uint8_t dec_hash[32] = {0};
        size_t dec_hash_len = 0;
        bool dec_ok = pin_hash_enc_len <= sizeof(dec_hash) && fido2_pin_decrypt_with_protocol(
                                                                  proto,
                                                                  aes_key,
                                                                  pin_hash_enc,
                                                                  pin_hash_enc_len,
                                                                  dec_hash,
                                                                  sizeof(dec_hash),
                                                                  &dec_hash_len);
        fido2_crypto_secure_zero(hmac_key, sizeof(hmac_key));

        if(!dec_ok || dec_hash_len != FIDO2_PIN_HASH_LEN) {
            fido2_crypto_secure_zero(aes_key, sizeof(aes_key));
            fido2_crypto_secure_zero(dec_hash, sizeof(dec_hash));
            return FIDO2_ERR_INVALID_PARAMETER;
        }

        bool match =
            fido2_crypto_constant_time_equal(dec_hash, state->pin_hash, FIDO2_PIN_HASH_LEN);
        fido2_crypto_secure_zero(dec_hash, sizeof(dec_hash));
        if(!match) {
            fido2_crypto_secure_zero(aes_key, sizeof(aes_key));
            if(state->pin_retries > 0) state->pin_retries--;
            state->consecutive_mismatches++;
            fido2_pin_save(state, store_dir);
            fido2_pin_regen_key_agreement(state);
            if(state->pin_retries == 0) return FIDO2_ERR_PIN_BLOCKED;
            if(state->consecutive_mismatches >= 3) {
                state->auth_blocked = true;
                return FIDO2_ERR_PIN_AUTH_BLOCKED;
            }
            return FIDO2_ERR_PIN_INVALID;
        }

        state->pin_retries = FIDO2_PIN_RETRIES_MAX;
        state->consecutive_mismatches = 0;
        fido2_pin_save(state, store_dir);

        fido2_crypto_random(state->pin_token, FIDO2_PIN_TOKEN_LEN);
        state->pin_token_active = true;
        state->pin_token_issued_ms = now_ms;
        state->pin_token_permissions = (sub == PinSubGetPinUvAuthTokenUsingPinWithPermissions) ?
                                           perms :
                                           (FIDO2_PIN_PERM_MC | FIDO2_PIN_PERM_GA);
        state->pin_token_rp_set =
            (sub == PinSubGetPinUvAuthTokenUsingPinWithPermissions && has_rp_id);
        if(state->pin_token_rp_set) {
            fido2_crypto_sha256((const uint8_t*)rp_id, strlen(rp_id), state->pin_token_rp_hash);
        }

        uint8_t enc_token[FIDO2_PIN_TOKEN_LEN + FIDO2_PIN_IV_LEN];
        size_t enc_token_len = 0;
        bool enc_ok = fido2_pin_encrypt_with_protocol(
            proto,
            aes_key,
            state->pin_token,
            FIDO2_PIN_TOKEN_LEN,
            enc_token,
            sizeof(enc_token),
            &enc_token_len);
        fido2_crypto_secure_zero(aes_key, sizeof(aes_key));
        if(!enc_ok) return FIDO2_ERR_OTHER;

        if(!fido2_cbor_encode_map(&enc, 1) || !fido2_cbor_encode_uint(&enc, 0x02) ||
           !fido2_cbor_encode_bytes(&enc, enc_token, enc_token_len)) {
            return FIDO2_ERR_OTHER;
        }
        *out_len = fido2_cbor_encoder_size(&enc);
        return FIDO2_OK;
    }
    default:
        return FIDO2_ERR_INVALID_SUBCOMMAND;
    }
}

uint8_t fido2_pin_verify_auth(
    const Fido2PinState* state,
    uint32_t now_ms,
    uint64_t pin_protocol,
    const uint8_t* msg,
    size_t msg_len,
    const uint8_t* pin_auth,
    size_t pin_auth_len,
    const char* rp_id,
    uint64_t required_perm) {
    if(!state) return FIDO2_ERR_INVALID_PARAMETER;
    if(!state->pin_set && !state->uv_pin_set) return FIDO2_ERR_PIN_NOT_SET;
    if(!state->pin_token_active) return FIDO2_ERR_PIN_TOKEN_EXPIRED;
    if((uint32_t)(now_ms - state->pin_token_issued_ms) > FIDO2_PIN_TOKEN_TIMEOUT_MS) {
        return FIDO2_ERR_PIN_TOKEN_EXPIRED;
    }
    if(pin_protocol != FIDO2_PIN_PROTOCOL_V1 && pin_protocol != FIDO2_PIN_PROTOCOL_V2) {
        return FIDO2_ERR_INVALID_PARAMETER;
    }
    if((state->pin_token_permissions & required_perm) != required_perm) {
        return FIDO2_ERR_PIN_AUTH_INVALID;
    }
    if(state->pin_token_rp_set) {
        if(!rp_id) return FIDO2_ERR_PIN_AUTH_INVALID;
        uint8_t rp_hash[32];
        fido2_crypto_sha256((const uint8_t*)rp_id, strlen(rp_id), rp_hash);
        bool rp_ok = memcmp(rp_hash, state->pin_token_rp_hash, 32) == 0;
        if(!rp_ok) return FIDO2_ERR_PIN_AUTH_INVALID;
    }
    if(!fido2_pin_check_mac(
           pin_protocol, state->pin_token, msg, msg_len, NULL, 0, pin_auth, pin_auth_len)) {
        return FIDO2_ERR_PIN_AUTH_INVALID;
    }
    return FIDO2_OK;
}
