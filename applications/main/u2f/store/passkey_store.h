/*
 * Atomic, enclave-sealed passkey store under /ext/u2f/passkeys/.
 * Adapted from ZeroFIDO (https://github.com/MinorGlitch/zerofido, commit 358ef94)
 * Copyright (C) 2026 Alex Stoyanov
 * Licensed under GPL-3.0-or-later.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../ctap2/types.h"

#define FIDO2_PASSKEYS_DIR "/ext/u2f/passkeys"

typedef struct {
    uint32_t generation;
    uint32_t counter_floor;
    bool pin_set;
    uint8_t pin_retries;
    bool pin_locked_out;
    bool uv_pin_set;
    uint8_t uv_pin_retries;
    bool uv_pin_locked_out;
    uint8_t min_pin_length;
    bool always_uv;
    bool warning_seen;
    bool rollback_detected;
    bool initialized;
} PasskeyStoreState;

#ifdef U2F_HOST_TEST
typedef uint32_t (*PasskeyHostRtcGetFn)(uint8_t reg_index, void* ctx);
typedef void (*PasskeyHostRtcSetFn)(uint8_t reg_index, uint32_t value, void* ctx);
void passkey_store_set_host_test_env(
    const char* int_state_path,
    PasskeyHostRtcGetFn rtc_get,
    PasskeyHostRtcSetFn rtc_set,
    void* ctx);
#endif

bool passkey_state_load(PasskeyStoreState* state);
bool passkey_state_save(PasskeyStoreState* state);
bool passkey_state_reset(PasskeyStoreState* state);

bool passkey_store_atomic_write(
    const char* dir,
    const char* filename,
    const uint8_t* data,
    size_t len);

bool passkey_store_read_file(
    const char* dir,
    const char* filename,
    uint8_t* buf,
    size_t capacity,
    size_t* out_len);

bool passkey_store_remove_file(const char* dir, const char* filename);

bool passkey_store_init(Fido2CredentialStore* store, const char* dir);

bool passkey_store_prepare_credential(
    Fido2CredentialRecord* record,
    const char* rp_id,
    const uint8_t* user_id,
    size_t user_id_len,
    const char* user_name,
    const char* user_display_name,
    bool resident_key,
    uint8_t cred_protect,
    bool hmac_secret);

bool passkey_store_add(
    Fido2CredentialStore* store,
    const char* dir,
    const Fido2CredentialRecord* record);

bool passkey_store_load_by_index(
    const Fido2CredentialStore* store,
    const char* dir,
    size_t index,
    Fido2CredentialRecord* out_record);

bool passkey_store_delete_by_index(Fido2CredentialStore* store, const char* dir, size_t index);

bool passkey_store_update_user_info(
    Fido2CredentialStore* store,
    const char* dir,
    size_t index,
    const uint8_t* user_id,
    size_t user_id_len,
    const char* user_name,
    const char* user_display_name);

bool passkey_store_has_resident_for_user(
    const Fido2CredentialStore* store,
    const char* dir,
    const char* rp_id,
    const uint8_t* user_id,
    size_t user_id_len);

bool passkey_store_delete_resident_for_user(
    Fido2CredentialStore* store,
    const char* dir,
    const char* rp_id,
    const uint8_t* user_id,
    size_t user_id_len);

bool passkey_store_wipe_all(Fido2CredentialStore* store, const char* dir);

bool passkey_store_find_by_id(
    const Fido2CredentialStore* store,
    const uint8_t* cred_id,
    size_t cred_id_len,
    size_t* out_index);

size_t passkey_store_find_by_rp_hash(
    const Fido2CredentialStore* store,
    const uint8_t rp_id_hash[32],
    uint16_t* out_indices,
    size_t max_out);
