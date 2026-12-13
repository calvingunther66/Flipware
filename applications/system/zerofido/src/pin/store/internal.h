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

#pragma once

#include <stdint.h>

#include <storage/storage.h>

#include "../../zerofido_types.h"

/*
 * v2 path intentionally ignores pre-overhaul development PIN files. Several NFC
 * bring-up builds could persist a ClientPIN hash before the transport/session
 * ownership was stable; reusing that state makes readers report "incorrect PIN"
 * without ever issuing setPIN again.
 */
#define ZF_PIN_FILE_PATH ZF_APP_DATA_DIR "/client_pin_v2.bin"
#define ZF_PIN_FILE_TEMP_PATH ZF_APP_DATA_DIR "/client_pin_v2.tmp"
#define ZF_PIN_FILE_MAGIC 0x50494E31UL
#define ZF_PIN_FILE_VERSION 1U
#define ZF_PIN_FILE_VERSION_V2 2U
#define ZF_PIN_FILE_FLAG_AUTH_BLOCKED 0x01U
#define ZF_PIN_RETRY_SEAL_MAGIC 0x504E5231UL
#define ZF_PIN_RETRY_SEAL_V2_MAGIC 0x504E5232UL
#define ZF_PIN_RETRY_SEAL_SIZE 32U

/*
 * Internal flash anchor binds PIN presence, monotonic generation, retry count,
 * and lockout state to non-removable storage so deleting or rolling back the
 * SD card PIN file fails closed.
 */
#define ZF_PIN_ANCHOR_PATH INT_PATH(".zerofido_pin.state")
#define ZF_PIN_ANCHOR_TEMP_PATH INT_PATH(".zerofido_pin.tmp")
#define ZF_PIN_ANCHOR_MAGIC 0x5A465041UL /* "ZFPA" */
#define ZF_PIN_ANCHOR_VERSION 1U
#define ZF_PIN_ANCHOR_HASH_DIGEST_LEN 16U
#define ZF_PIN_ANCHOR_INTEGRITY_DIGEST_LEN 16U

/*
 * Persisted PIN file format. The PIN hash is encrypted with the device unique
 * enclave key; retry/auth-block state is additionally sealed to the PIN hash so
 * file rollback or counter splicing is detected on load.
 */
typedef struct {
    uint32_t magic;
    uint8_t version;
    uint8_t pin_retries;
    uint8_t pin_consecutive_mismatches;
    uint8_t flags;
    uint8_t iv[ZF_WRAP_IV_LEN];
    uint8_t encrypted_pin_hash[ZF_PIN_HASH_LEN];
} ZfPinFileRecordBase;

typedef struct {
    uint32_t magic;
    uint8_t pin_retries;
    uint8_t pin_consecutive_mismatches;
    uint8_t flags;
    uint8_t reserved;
    uint8_t digest[24];
} ZfPinRetrySeal;

typedef struct {
    ZfPinFileRecordBase base;
    uint8_t retry_seal_iv[ZF_WRAP_IV_LEN];
    uint8_t encrypted_retry_seal[ZF_PIN_RETRY_SEAL_SIZE];
} ZfPinFileRecord;

typedef struct {
    ZfPinFileRecordBase base;
    uint32_t generation;
    uint8_t retry_seal_iv[ZF_WRAP_IV_LEN];
    uint8_t encrypted_retry_seal[ZF_PIN_RETRY_SEAL_SIZE];
} ZfPinFileRecordV2;

typedef struct {
    uint32_t magic;
    uint8_t version;
    uint8_t pin_set;
    uint8_t pin_retries;
    uint8_t pin_consecutive_mismatches;
    uint8_t flags;
    uint8_t locked_out;
    uint8_t reserved[2];
    uint32_t generation;
    uint8_t pin_hash_digest[ZF_PIN_ANCHOR_HASH_DIGEST_LEN];
    uint8_t integrity_digest[ZF_PIN_ANCHOR_INTEGRITY_DIGEST_LEN];
} ZfPinAnchorPlain;
_Static_assert(sizeof(ZfPinAnchorPlain) == 48U, "ZfPinAnchorPlain must be 48 bytes");

typedef struct {
    uint8_t iv[ZF_WRAP_IV_LEN];
    uint8_t sealed[sizeof(ZfPinAnchorPlain)];
} ZfPinAnchorFile;
_Static_assert(sizeof(ZfPinAnchorFile) == 64U, "ZfPinAnchorFile must be 64 bytes");
