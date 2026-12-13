/*
 * ZeroFIDO
 * Copyright (C) 2026 Alex Stoyanov
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, version 3 or later.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program. If not, see <https://www.gnu.org/licenses/>.
 */

#include "state_store.h"
#include "internal.h"

#include <furi_hal.h>
#include <furi_hal_random.h>
#include <string.h>

#include "../../zerofido_crypto.h"
#include "../../zerofido_storage.h"

typedef enum {
    ZfPinAnchorMissing = 0,
    ZfPinAnchorOk,
    ZfPinAnchorInvalid,
} ZfPinAnchorLoadStatus;

static void zf_pin_write_le32(uint8_t out[4], uint32_t value) {
    out[0] = (uint8_t)(value & 0xFFU);
    out[1] = (uint8_t)((value >> 8U) & 0xFFU);
    out[2] = (uint8_t)((value >> 16U) & 0xFFU);
    out[3] = (uint8_t)((value >> 24U) & 0xFFU);
}

/* Writes an invalid-version record when retry state persistence must fail closed. */
static bool zf_pin_invalidate_persisted_state(Storage *storage) {
    const ZfPinFileRecordV2 invalid_record = {
        .base =
            {
                .magic = ZF_PIN_FILE_MAGIC,
                .version = UINT8_MAX,
            },
    };
    File *file = storage_file_alloc(storage);
    bool ok = false;

    if (!file) {
        return false;
    }
    if (storage_file_open(file, ZF_PIN_FILE_PATH, FSAM_WRITE, FSOM_CREATE_ALWAYS)) {
        ok = storage_file_write(file, &invalid_record, sizeof(invalid_record)) ==
             sizeof(invalid_record);
        storage_file_close(file);
    }
    storage_file_free(file);
    return ok;
}

static void zf_pin_compute_pin_hash_digest(const uint8_t pin_hash[ZF_PIN_HASH_LEN],
                                           uint8_t out_digest[ZF_PIN_ANCHOR_HASH_DIGEST_LEN]) {
    static const uint8_t domain[8] = {'Z', 'F', 'P', 'I', 'N', 'H', 'D', 1U};
    uint8_t full_digest[32];

    zf_crypto_sha256_concat(domain, sizeof(domain), pin_hash, ZF_PIN_HASH_LEN, full_digest);
    memcpy(out_digest, full_digest, ZF_PIN_ANCHOR_HASH_DIGEST_LEN);
    zf_crypto_secure_zero(full_digest, sizeof(full_digest));
}

static void zf_pin_compute_anchor_digest(const uint8_t iv[ZF_WRAP_IV_LEN],
                                         const ZfPinAnchorPlain *plain,
                                         uint8_t out_digest[ZF_PIN_ANCHOR_INTEGRITY_DIGEST_LEN]) {
    static const uint8_t domain[8] = {'Z', 'F', 'P', 'A', 'N', 'C', 'H', 1U};
    uint8_t material[sizeof(domain) + ZF_WRAP_IV_LEN + 16U + ZF_PIN_ANCHOR_HASH_DIGEST_LEN];
    uint8_t full_digest[32];
    size_t offset = 0U;

    memcpy(material + offset, domain, sizeof(domain));
    offset += sizeof(domain);
    memcpy(material + offset, iv, ZF_WRAP_IV_LEN);
    offset += ZF_WRAP_IV_LEN;
    zf_pin_write_le32(material + offset, plain->magic);
    offset += 4U;
    material[offset++] = plain->version;
    material[offset++] = plain->pin_set;
    material[offset++] = plain->pin_retries;
    material[offset++] = plain->pin_consecutive_mismatches;
    material[offset++] = plain->flags;
    material[offset++] = plain->locked_out;
    material[offset++] = plain->reserved[0];
    material[offset++] = plain->reserved[1];
    zf_pin_write_le32(material + offset, plain->generation);
    offset += 4U;
    memcpy(material + offset, plain->pin_hash_digest, sizeof(plain->pin_hash_digest));
    offset += sizeof(plain->pin_hash_digest);

    zf_crypto_sha256(material, offset, full_digest);
    memcpy(out_digest, full_digest, ZF_PIN_ANCHOR_INTEGRITY_DIGEST_LEN);
    zf_crypto_secure_zero(material, sizeof(material));
    zf_crypto_secure_zero(full_digest, sizeof(full_digest));
}

static ZfPinAnchorLoadStatus zf_pin_anchor_load(Storage *storage, ZfPinAnchorPlain *out_anchor) {
    ZfPinAnchorFile file = {0};
    ZfPinAnchorPlain plain = {0};
    uint8_t expected_digest[ZF_PIN_ANCHOR_INTEGRITY_DIGEST_LEN];
    size_t raw_size = 0U;
    bool ok = false;

    if (!storage || !out_anchor) {
        return ZfPinAnchorInvalid;
    }
    memset(out_anchor, 0, sizeof(*out_anchor));

    if (!zf_storage_read_file(storage, ZF_PIN_ANCHOR_PATH, (uint8_t *)&file, sizeof(file),
                              &raw_size)) {
        return storage_file_exists(storage, ZF_PIN_ANCHOR_PATH) ? ZfPinAnchorInvalid
                                                                : ZfPinAnchorMissing;
    }
    if (raw_size != sizeof(file)) {
        zf_crypto_secure_zero(&file, sizeof(file));
        return ZfPinAnchorInvalid;
    }

    if (!furi_hal_crypto_enclave_load_key(FURI_HAL_CRYPTO_ENCLAVE_UNIQUE_KEY_SLOT, file.iv)) {
        zf_crypto_secure_zero(&file, sizeof(file));
        return ZfPinAnchorInvalid;
    }
    ok = furi_hal_crypto_decrypt(file.sealed, (uint8_t *)&plain, sizeof(plain));
    furi_hal_crypto_enclave_unload_key(FURI_HAL_CRYPTO_ENCLAVE_UNIQUE_KEY_SLOT);
    if (!ok || plain.magic != ZF_PIN_ANCHOR_MAGIC || plain.version != ZF_PIN_ANCHOR_VERSION ||
        plain.pin_set > 1U || plain.pin_retries > ZF_PIN_RETRIES_MAX ||
        plain.pin_consecutive_mismatches > 3U ||
        (plain.flags & ~ZF_PIN_FILE_FLAG_AUTH_BLOCKED) != 0U ||
        plain.locked_out != (plain.pin_retries == 0U ? 1U : 0U) || plain.reserved[0] != 0U ||
        plain.reserved[1] != 0U) {
        zf_crypto_secure_zero(&file, sizeof(file));
        zf_crypto_secure_zero(&plain, sizeof(plain));
        return ZfPinAnchorInvalid;
    }

    zf_pin_compute_anchor_digest(file.iv, &plain, expected_digest);
    ok = zf_crypto_constant_time_equal(plain.integrity_digest, expected_digest,
                                       sizeof(expected_digest));
    zf_crypto_secure_zero(&file, sizeof(file));
    zf_crypto_secure_zero(expected_digest, sizeof(expected_digest));
    if (!ok) {
        zf_crypto_secure_zero(&plain, sizeof(plain));
        return ZfPinAnchorInvalid;
    }

    *out_anchor = plain;
    zf_crypto_secure_zero(&plain, sizeof(plain));
    return ZfPinAnchorOk;
}

static bool zf_pin_anchor_persist(Storage *storage, const uint8_t pin_hash[ZF_PIN_HASH_LEN],
                                  uint8_t pin_retries, uint8_t pin_consecutive_mismatches,
                                  uint8_t flags, uint32_t generation) {
    ZfPinAnchorPlain plain = {
        .magic = ZF_PIN_ANCHOR_MAGIC,
        .version = ZF_PIN_ANCHOR_VERSION,
        .pin_set = 1U,
        .pin_retries = pin_retries,
        .pin_consecutive_mismatches = pin_consecutive_mismatches,
        .flags = flags,
        .locked_out = (pin_retries == 0U) ? 1U : 0U,
        .generation = generation,
    };
    ZfPinAnchorFile file = {0};
    bool ok = false;

    if (!storage || !pin_hash || pin_retries > ZF_PIN_RETRIES_MAX ||
        pin_consecutive_mismatches > 3U || (flags & ~ZF_PIN_FILE_FLAG_AUTH_BLOCKED) != 0U) {
        return false;
    }

    zf_pin_compute_pin_hash_digest(pin_hash, plain.pin_hash_digest);
    furi_hal_random_fill_buf(file.iv, sizeof(file.iv));
    zf_pin_compute_anchor_digest(file.iv, &plain, plain.integrity_digest);

    if (!furi_hal_crypto_enclave_load_key(FURI_HAL_CRYPTO_ENCLAVE_UNIQUE_KEY_SLOT, file.iv)) {
        zf_crypto_secure_zero(&plain, sizeof(plain));
        zf_crypto_secure_zero(&file, sizeof(file));
        return false;
    }
    ok = furi_hal_crypto_encrypt((const uint8_t *)&plain, file.sealed, sizeof(plain));
    furi_hal_crypto_enclave_unload_key(FURI_HAL_CRYPTO_ENCLAVE_UNIQUE_KEY_SLOT);
    zf_crypto_secure_zero(&plain, sizeof(plain));
    if (!ok) {
        zf_crypto_secure_zero(&file, sizeof(file));
        return false;
    }

    ok = zf_storage_write_file_atomic(storage, ZF_PIN_ANCHOR_PATH, ZF_PIN_ANCHOR_TEMP_PATH,
                                      (const uint8_t *)&file, sizeof(file));
    zf_crypto_secure_zero(&file, sizeof(file));
    return ok;
}

/* Digest binds retry counters and auth-blocked flag to the encrypted PIN hash. */
static void zf_pin_compute_retry_state_digest(const uint8_t pin_hash[ZF_PIN_HASH_LEN],
                                              uint8_t pin_retries,
                                              uint8_t pin_consecutive_mismatches, uint8_t flags,
                                              bool include_generation, uint32_t generation,
                                              uint8_t digest[32]) {
    uint8_t material[ZF_PIN_HASH_LEN + 7];
    size_t len = ZF_PIN_HASH_LEN + 3U;

    memcpy(material, pin_hash, ZF_PIN_HASH_LEN);
    material[ZF_PIN_HASH_LEN + 0] = pin_retries;
    material[ZF_PIN_HASH_LEN + 1] = pin_consecutive_mismatches;
    material[ZF_PIN_HASH_LEN + 2] = flags;
    if (include_generation) {
        zf_pin_write_le32(material + ZF_PIN_HASH_LEN + 3U, generation);
        len = ZF_PIN_HASH_LEN + 7U;
    }
    zf_crypto_sha256(material, len, digest);
    zf_crypto_secure_zero(material, sizeof(material));
}

/* Encrypts retry counters separately so partial tampering blocks PIN use. */
static bool zf_pin_seal_retry_state(const uint8_t pin_hash[ZF_PIN_HASH_LEN], uint8_t pin_retries,
                                    uint8_t pin_consecutive_mismatches, uint8_t flags,
                                    uint32_t generation, uint8_t iv[ZF_WRAP_IV_LEN],
                                    uint8_t sealed[ZF_PIN_RETRY_SEAL_SIZE]) {
    ZfPinRetrySeal plain = {
        .magic = ZF_PIN_RETRY_SEAL_V2_MAGIC,
        .pin_retries = pin_retries,
        .pin_consecutive_mismatches = pin_consecutive_mismatches,
        .flags = flags,
    };
    uint8_t digest[32];

    zf_pin_compute_retry_state_digest(pin_hash, pin_retries, pin_consecutive_mismatches, flags,
                                      true, generation, digest);
    memcpy(plain.digest, digest, sizeof(plain.digest));
    furi_hal_random_fill_buf(iv, ZF_WRAP_IV_LEN);
    if (!furi_hal_crypto_enclave_load_key(FURI_HAL_CRYPTO_ENCLAVE_UNIQUE_KEY_SLOT, iv)) {
        zf_crypto_secure_zero(&plain, sizeof(plain));
        zf_crypto_secure_zero(digest, sizeof(digest));
        return false;
    }

    bool ok = furi_hal_crypto_encrypt((const uint8_t *)&plain, sealed, sizeof(plain));
    furi_hal_crypto_enclave_unload_key(FURI_HAL_CRYPTO_ENCLAVE_UNIQUE_KEY_SLOT);
    zf_crypto_secure_zero(&plain, sizeof(plain));
    zf_crypto_secure_zero(digest, sizeof(digest));
    return ok;
}

/* Verifies the retry seal before accepting persisted PIN state. */
static bool zf_pin_verify_retry_state(const uint8_t pin_hash[ZF_PIN_HASH_LEN], uint8_t pin_retries,
                                      uint8_t pin_consecutive_mismatches, uint8_t flags,
                                      bool include_generation, uint32_t generation,
                                      const uint8_t iv[ZF_WRAP_IV_LEN],
                                      const uint8_t sealed[ZF_PIN_RETRY_SEAL_SIZE]) {
    ZfPinRetrySeal plain = {0};
    uint8_t digest[32];
    const uint32_t expected_magic =
        include_generation ? ZF_PIN_RETRY_SEAL_V2_MAGIC : ZF_PIN_RETRY_SEAL_MAGIC;

    if (!furi_hal_crypto_enclave_load_key(FURI_HAL_CRYPTO_ENCLAVE_UNIQUE_KEY_SLOT, iv)) {
        return false;
    }

    bool ok = furi_hal_crypto_decrypt(sealed, (uint8_t *)&plain, sizeof(plain));
    furi_hal_crypto_enclave_unload_key(FURI_HAL_CRYPTO_ENCLAVE_UNIQUE_KEY_SLOT);
    if (!ok || plain.magic != expected_magic || plain.pin_retries != pin_retries ||
        plain.pin_consecutive_mismatches != pin_consecutive_mismatches || plain.flags != flags ||
        plain.reserved != 0U) {
        zf_crypto_secure_zero(&plain, sizeof(plain));
        return false;
    }

    zf_pin_compute_retry_state_digest(pin_hash, pin_retries, pin_consecutive_mismatches, flags,
                                      include_generation, generation, digest);
    ok = zf_crypto_constant_time_equal(plain.digest, digest, sizeof(plain.digest));
    zf_crypto_secure_zero(&plain, sizeof(plain));
    zf_crypto_secure_zero(digest, sizeof(digest));
    return ok;
}

/* Recovers or removes files left by interrupted PIN persistence. */
void zf_pin_state_store_cleanup_temp(Storage *storage) {
    zf_storage_recover_atomic_file(storage, ZF_PIN_FILE_PATH, ZF_PIN_FILE_TEMP_PATH);
    zf_storage_recover_atomic_file(storage, ZF_PIN_ANCHOR_PATH, ZF_PIN_ANCHOR_TEMP_PATH);
}

/* Loads and authenticates persisted PIN hash/retry state against internal flash anchor. */
ZfPinLoadStatus zf_pin_state_store_load(Storage *storage, uint8_t pin_hash[ZF_PIN_HASH_LEN],
                                        uint8_t *pin_retries, uint8_t *pin_consecutive_mismatches,
                                        bool *pin_auth_blocked) {
    uint8_t raw[sizeof(ZfPinFileRecordV2)];
    const ZfPinFileRecordBase *base = NULL;
    const uint8_t *retry_seal_iv = NULL;
    const uint8_t *encrypted_retry_seal = NULL;
    uint32_t sd_generation = 0U;
    bool has_generation = false;
    size_t raw_size = 0U;
    bool ok = false;
    ZfPinAnchorPlain anchor = {0};
    ZfPinAnchorLoadStatus anchor_status = ZfPinAnchorMissing;
    uint8_t pin_hash_digest[ZF_PIN_ANCHOR_HASH_DIGEST_LEN];
    ZfPinLoadStatus status = ZfPinLoadInvalid;

    if (!storage || !pin_hash || !pin_retries || !pin_consecutive_mismatches || !pin_auth_blocked) {
        return ZfPinLoadInvalid;
    }

    anchor_status = zf_pin_anchor_load(storage, &anchor);
    if (anchor_status == ZfPinAnchorInvalid) {
        goto cleanup;
    }

    if (!zf_storage_read_file(storage, ZF_PIN_FILE_PATH, raw, sizeof(raw), &raw_size)) {
        if (storage_file_exists(storage, ZF_PIN_FILE_PATH)) {
            goto cleanup;
        }
        if (anchor_status == ZfPinAnchorOk && anchor.pin_set != 0U) {
            goto cleanup;
        }
        status = ZfPinLoadMissing;
        goto cleanup;
    }

    if (raw_size == sizeof(ZfPinFileRecordV2)) {
        const ZfPinFileRecordV2 *record_v2 = (const ZfPinFileRecordV2 *)raw;
        base = &record_v2->base;
        sd_generation = record_v2->generation;
        retry_seal_iv = record_v2->retry_seal_iv;
        encrypted_retry_seal = record_v2->encrypted_retry_seal;
        has_generation = true;
        if (base->version != ZF_PIN_FILE_VERSION_V2 || sd_generation == 0U) {
            goto cleanup;
        }
    } else if (raw_size == sizeof(ZfPinFileRecord)) {
        const ZfPinFileRecord *record_v1 = (const ZfPinFileRecord *)raw;
        base = &record_v1->base;
        sd_generation = 0U;
        retry_seal_iv = record_v1->retry_seal_iv;
        encrypted_retry_seal = record_v1->encrypted_retry_seal;
        has_generation = false;
        if (base->version != ZF_PIN_FILE_VERSION) {
            goto cleanup;
        }
    } else {
        goto cleanup;
    }

    if (base->magic != ZF_PIN_FILE_MAGIC || base->pin_retries > ZF_PIN_RETRIES_MAX ||
        base->pin_consecutive_mismatches > 3U ||
        (base->flags & ~ZF_PIN_FILE_FLAG_AUTH_BLOCKED) != 0U) {
        goto cleanup;
    }

    if (!furi_hal_crypto_enclave_load_key(FURI_HAL_CRYPTO_ENCLAVE_UNIQUE_KEY_SLOT, base->iv)) {
        goto cleanup;
    }
    ok = furi_hal_crypto_decrypt(base->encrypted_pin_hash, pin_hash,
                                 sizeof(base->encrypted_pin_hash));
    furi_hal_crypto_enclave_unload_key(FURI_HAL_CRYPTO_ENCLAVE_UNIQUE_KEY_SLOT);
    if (!ok) {
        goto cleanup;
    }
    if (!zf_pin_verify_retry_state(pin_hash, base->pin_retries, base->pin_consecutive_mismatches,
                                   base->flags, has_generation, sd_generation, retry_seal_iv,
                                   encrypted_retry_seal)) {
        zf_crypto_secure_zero(pin_hash, ZF_PIN_HASH_LEN);
        goto cleanup;
    }

    zf_pin_compute_pin_hash_digest(pin_hash, pin_hash_digest);
    if (anchor_status == ZfPinAnchorMissing) {
        /*
         * First-time upgrade from an existing SD card client_pin_v2.bin with no
         * internal flash anchor yet: lazily create the anchor on first valid load.
         */
        if (!zf_pin_anchor_persist(storage, pin_hash, base->pin_retries,
                                   base->pin_consecutive_mismatches, base->flags, sd_generation)) {
            zf_crypto_secure_zero(pin_hash, ZF_PIN_HASH_LEN);
            goto cleanup;
        }
    } else {
        if (anchor.pin_set == 0U || sd_generation != anchor.generation ||
            base->pin_retries > anchor.pin_retries || base->pin_retries != anchor.pin_retries ||
            (anchor.locked_out != 0U && base->pin_retries != 0U) ||
            base->pin_consecutive_mismatches != anchor.pin_consecutive_mismatches ||
            base->flags != anchor.flags ||
            !zf_crypto_constant_time_equal(pin_hash_digest, anchor.pin_hash_digest,
                                           sizeof(pin_hash_digest))) {
            zf_crypto_secure_zero(pin_hash, ZF_PIN_HASH_LEN);
            goto cleanup;
        }
    }

    *pin_retries = base->pin_retries;
    *pin_consecutive_mismatches = base->pin_consecutive_mismatches;
    *pin_auth_blocked = (base->flags & ZF_PIN_FILE_FLAG_AUTH_BLOCKED) != 0U;
    status = ZfPinLoadOk;

cleanup:
    zf_crypto_secure_zero(&anchor, sizeof(anchor));
    zf_crypto_secure_zero(pin_hash_digest, sizeof(pin_hash_digest));
    zf_crypto_secure_zero(raw, sizeof(raw));
    return status;
}

/* Publishes a fresh encrypted PIN state file and internal flash anchor atomically. */
bool zf_pin_state_store_persist(Storage *storage, const ZfClientPinState *state) {
    ZfPinFileRecordV2 record = {0};
    ZfPinAnchorPlain anchor = {0};
    ZfPinAnchorLoadStatus anchor_status = ZfPinAnchorMissing;
    uint32_t next_generation = 1U;
    bool ok = false;

    if (!storage || !state) {
        return false;
    }
    if (!state->pin_set) {
        return true;
    }
    if (state->pin_retries > ZF_PIN_RETRIES_MAX || state->pin_consecutive_mismatches > 3U) {
        return false;
    }

    anchor_status = zf_pin_anchor_load(storage, &anchor);
    if (anchor_status == ZfPinAnchorInvalid) {
        return false;
    }
    if (anchor_status == ZfPinAnchorOk) {
        if (anchor.generation == UINT32_MAX) {
            zf_crypto_secure_zero(&anchor, sizeof(anchor));
            return false;
        }
        next_generation = anchor.generation + 1U;
    }
    zf_crypto_secure_zero(&anchor, sizeof(anchor));

    if (!zf_storage_ensure_app_data_dir(storage)) {
        return false;
    }

    record.base.magic = ZF_PIN_FILE_MAGIC;
    record.base.version = ZF_PIN_FILE_VERSION_V2;
    record.base.pin_retries = state->pin_retries;
    record.base.pin_consecutive_mismatches = state->pin_consecutive_mismatches;
    record.base.flags = state->pin_auth_blocked ? ZF_PIN_FILE_FLAG_AUTH_BLOCKED : 0U;
    record.generation = next_generation;

    furi_hal_random_fill_buf(record.base.iv, sizeof(record.base.iv));
    if (!furi_hal_crypto_enclave_load_key(FURI_HAL_CRYPTO_ENCLAVE_UNIQUE_KEY_SLOT,
                                          record.base.iv)) {
        return false;
    }
    ok = furi_hal_crypto_encrypt(state->pin_hash, record.base.encrypted_pin_hash,
                                 sizeof(record.base.encrypted_pin_hash));
    furi_hal_crypto_enclave_unload_key(FURI_HAL_CRYPTO_ENCLAVE_UNIQUE_KEY_SLOT);
    if (!ok) {
        return false;
    }
    if (!zf_pin_seal_retry_state(state->pin_hash, state->pin_retries,
                                 state->pin_consecutive_mismatches, record.base.flags,
                                 record.generation, record.retry_seal_iv,
                                 record.encrypted_retry_seal)) {
        return false;
    }

    /*
     * Update the internal flash anchor before publishing the SD card file so
     * removing the SD card mid-write leaves the stricter anchor in internal flash
     * and forces subsequent loads to fail closed.
     */
    if (!zf_pin_anchor_persist(storage, state->pin_hash, state->pin_retries,
                               state->pin_consecutive_mismatches, record.base.flags,
                               record.generation)) {
        return false;
    }

    return zf_storage_write_file_atomic(storage, ZF_PIN_FILE_PATH, ZF_PIN_FILE_TEMP_PATH,
                                        (const uint8_t *)&record, sizeof(record));
}

bool zf_pin_state_store_fail_closed(Storage *storage, const ZfClientPinState *state) {
    if (!storage || !state) {
        return false;
    }
    if (!state->pin_set) {
        return true;
    }

    return zf_pin_invalidate_persisted_state(storage);
}

bool zf_pin_state_store_clear(Storage *storage) {
    if (!storage) {
        return false;
    }
    if (!zf_storage_remove_atomic_file(storage, ZF_PIN_FILE_PATH, ZF_PIN_FILE_TEMP_PATH)) {
        return false;
    }
    return zf_storage_remove_atomic_file(storage, ZF_PIN_ANCHOR_PATH, ZF_PIN_ANCHOR_TEMP_PATH);
}
