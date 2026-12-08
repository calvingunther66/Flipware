/*
 * Flipware U2F / FIDO2 (CTAP2) types and constants.
 * Adapted from ZeroFIDO (https://github.com/MinorGlitch/zerofido, commit 358ef94)
 * Copyright (C) 2026 Alex Stoyanov
 * Licensed under GPL-3.0-or-later.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define FIDO2_AAGUID_LEN            16U
#define FIDO2_MAX_MSG_SIZE          1024U
#define FIDO2_MAX_CREDENTIALS       32U
#define FIDO2_MAX_ALLOW_LIST        32U
#define FIDO2_CREDENTIAL_ID_LEN     32U
#define FIDO2_LEGACY_HANDLE_MIN_LEN 64U
#define FIDO2_LEGACY_HANDLE_MAX_LEN 65U
#define FIDO2_PRIVATE_KEY_LEN       32U
#define FIDO2_PUBLIC_KEY_LEN        32U
#define FIDO2_WRAP_IV_LEN           16U
#define FIDO2_CLIENT_DATA_HASH_LEN  32U
#define FIDO2_MAX_RP_ID_LEN         256U
#define FIDO2_MAX_USER_ID_LEN       64U
#define FIDO2_MAX_USER_NAME_LEN     65U
#define FIDO2_MAX_DISPLAY_NAME_LEN  65U
#define FIDO2_ATTESTATION_CERT_MAX  768U

#define FIDO2_PIN_PROTOCOL_V1       1U
#define FIDO2_PIN_PROTOCOL_V2       2U
#define FIDO2_PIN_HASH_LEN          16U
#define FIDO2_PIN_TOKEN_LEN         32U
#define FIDO2_PIN_AUTH_MAX_LEN      32U
#define FIDO2_PIN_IV_LEN            16U
#define FIDO2_PIN_RETRIES_MAX       8U
#define FIDO2_UV_PIN_RETRIES_MAX    8U
#define FIDO2_UV_PIN_MIN_LENGTH     4U
#define FIDO2_UV_PIN_MAX_LENGTH     8U
#define FIDO2_MIN_PIN_LENGTH        4U
#define FIDO2_MAX_PIN_LENGTH        63U
#define FIDO2_PIN_NEW_BLOCK_MAX_LEN 64U
#define FIDO2_PIN_TOKEN_TIMEOUT_MS  30000U

#define FIDO2_PIN_PERM_MC   0x01U
#define FIDO2_PIN_PERM_GA   0x02U
#define FIDO2_PIN_PERM_CM   0x04U
#define FIDO2_PIN_PERM_BE   0x08U
#define FIDO2_PIN_PERM_LBW  0x10U
#define FIDO2_PIN_PERM_ACFG 0x20U

#define FIDO2_CRED_PROTECT_UV_OPTIONAL              0x01U
#define FIDO2_CRED_PROTECT_UV_OPTIONAL_WITH_CRED_ID 0x02U
#define FIDO2_CRED_PROTECT_UV_REQUIRED              0x03U

#define FIDO2_HMAC_SECRET_LEN     32U
#define FIDO2_HMAC_SALT_MAX_LEN   64U
#define FIDO2_HMAC_ENC_MAX_LEN    (FIDO2_HMAC_SALT_MAX_LEN + FIDO2_PIN_IV_LEN)
#define FIDO2_HMAC_OUTPUT_MAX_LEN (64U + FIDO2_PIN_IV_LEN)

#define FIDO2_APPROVAL_TIMEOUT_MS 30000U
#define FIDO2_RESET_WINDOW_MS     10000U

/* CTAP2 command bytes */
enum {
    Fido2CmdMakeCredential = 0x01,
    Fido2CmdGetAssertion = 0x02,
    Fido2CmdGetInfo = 0x04,
    Fido2CmdClientPin = 0x06,
    Fido2CmdReset = 0x07,
    Fido2CmdGetNextAssertion = 0x08,
    Fido2CmdCredMgmt = 0x0A,
    Fido2CmdSelection = 0x0B,
    Fido2CmdConfig = 0x0D,
};

/* CTAP2 status codes */
enum {
    FIDO2_OK = 0x00,
    FIDO2_ERR_INVALID_COMMAND = 0x01,
    FIDO2_ERR_INVALID_PARAMETER = 0x02,
    FIDO2_ERR_INVALID_LENGTH = 0x03,
    FIDO2_ERR_INVALID_CHANNEL = 0x0B,
    FIDO2_ERR_CBOR_UNEXPECTED_TYPE = 0x11,
    FIDO2_ERR_INVALID_CBOR = 0x12,
    FIDO2_ERR_MISSING_PARAMETER = 0x14,
    FIDO2_ERR_CREDENTIAL_EXCLUDED = 0x19,
    FIDO2_ERR_UNSUPPORTED_ALGORITHM = 0x26,
    FIDO2_ERR_OPERATION_DENIED = 0x27,
    FIDO2_ERR_KEY_STORE_FULL = 0x28,
    FIDO2_ERR_UNSUPPORTED_OPTION = 0x2B,
    FIDO2_ERR_INVALID_OPTION = 0x2C,
    FIDO2_ERR_KEEPALIVE_CANCEL = 0x2D,
    FIDO2_ERR_NO_CREDENTIALS = 0x2E,
    FIDO2_ERR_USER_ACTION_TIMEOUT = 0x2F,
    FIDO2_ERR_NOT_ALLOWED = 0x30,
    FIDO2_ERR_PIN_INVALID = 0x31,
    FIDO2_ERR_PIN_BLOCKED = 0x32,
    FIDO2_ERR_PIN_AUTH_INVALID = 0x33,
    FIDO2_ERR_PIN_AUTH_BLOCKED = 0x34,
    FIDO2_ERR_PIN_NOT_SET = 0x35,
    FIDO2_ERR_PIN_REQUIRED = 0x36,
    FIDO2_ERR_PIN_POLICY_VIOLATION = 0x37,
    FIDO2_ERR_PIN_TOKEN_EXPIRED = 0x38,
    FIDO2_ERR_UV_BLOCKED = 0x3B,
    FIDO2_ERR_INVALID_SUBCOMMAND = 0x3E,
    FIDO2_ERR_UV_INVALID = 0x3F,
    FIDO2_ERR_UNAUTHORIZED_PERMISSION = 0x40,
    FIDO2_ERR_OTHER = 0x7F,
};

typedef enum {
    Fido2AttestNone = 0,
    Fido2AttestPacked = 1,
} Fido2AttestationMode;

typedef struct {
    bool in_use;
    bool resident_key;
    uint8_t credential_id[FIDO2_CREDENTIAL_ID_LEN];
    size_t credential_id_len;
    char rp_id[FIDO2_MAX_RP_ID_LEN];
    uint8_t user_id[FIDO2_MAX_USER_ID_LEN];
    size_t user_id_len;
    char user_name[FIDO2_MAX_USER_NAME_LEN];
    char user_display_name[FIDO2_MAX_DISPLAY_NAME_LEN];
    uint8_t public_x[FIDO2_PUBLIC_KEY_LEN];
    uint8_t public_y[FIDO2_PUBLIC_KEY_LEN];
    uint8_t private_wrapped[FIDO2_PRIVATE_KEY_LEN];
    uint8_t private_iv[FIDO2_WRAP_IV_LEN];
    uint32_t created_at;
    uint8_t cred_protect;
    bool hmac_secret;
    uint8_t hmac_secret_without_uv[FIDO2_HMAC_SECRET_LEN];
    uint8_t hmac_secret_with_uv[FIDO2_HMAC_SECRET_LEN];
} Fido2CredentialRecord;

typedef struct {
    bool in_use;
    bool resident_key;
    uint8_t credential_id[FIDO2_CREDENTIAL_ID_LEN];
    uint8_t credential_id_len;
    uint8_t rp_id_hash[32];
    char rp_id[FIDO2_MAX_RP_ID_LEN];
    char user_name[FIDO2_MAX_USER_NAME_LEN];
    char filename[40];
    uint32_t created_at;
    uint8_t cred_protect;
} Fido2CredentialIndexEntry;

typedef struct {
    Fido2CredentialIndexEntry entries[FIDO2_MAX_CREDENTIALS];
    size_t count;
} Fido2CredentialStore;

typedef struct {
    uint8_t id[FIDO2_LEGACY_HANDLE_MAX_LEN];
    uint8_t len;
    bool truncated;
} Fido2CredentialDescriptor;

typedef struct {
    uint8_t private_key[FIDO2_PRIVATE_KEY_LEN];
    uint8_t public_x[FIDO2_PUBLIC_KEY_LEN];
    uint8_t public_y[FIDO2_PUBLIC_KEY_LEN];
} Fido2P256KeyAgreement;
