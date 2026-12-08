/*
 * CTAP2 clientPIN (Protocols 1 & 2) implementation.
 * Adapted from ZeroFIDO (https://github.com/MinorGlitch/zerofido, commit 358ef94)
 * Copyright (C) 2026 Alex Stoyanov
 * Licensed under GPL-3.0-or-later.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../store/passkey_store.h"
#include "types.h"

typedef struct {
    bool pin_set;
    uint8_t pin_hash[FIDO2_PIN_HASH_LEN];
    uint8_t pin_retries;
    uint8_t consecutive_mismatches;
    bool auth_blocked;
    PasskeyStoreState* store_state;

    /* Runtime-only secrets */
    uint8_t pin_token[FIDO2_PIN_TOKEN_LEN];
    bool pin_token_active;
    uint32_t pin_token_issued_ms;
    uint64_t pin_token_permissions;
    bool pin_token_rp_set;
    uint8_t pin_token_rp_hash[32];
    Fido2P256KeyAgreement key_agreement;
} Fido2PinState;

bool fido2_pin_init(Fido2PinState* state, const char* store_dir);
bool fido2_pin_init_with_state(
    Fido2PinState* state,
    const char* store_dir,
    PasskeyStoreState* store_state);
void fido2_pin_reset_runtime(Fido2PinState* state);
bool fido2_pin_is_set(const Fido2PinState* state);
uint8_t fido2_pin_get_retries(const Fido2PinState* state);

uint8_t fido2_pin_set_plaintext(Fido2PinState* state, const char* store_dir, const char* pin);
uint8_t fido2_pin_verify_plaintext(Fido2PinState* state, const char* store_dir, const char* pin);

uint8_t fido2_pin_handle_command(
    Fido2PinState* state,
    const char* store_dir,
    uint32_t now_ms,
    const uint8_t* req,
    size_t req_len,
    uint8_t* out,
    size_t out_capacity,
    size_t* out_len);

uint8_t fido2_pin_verify_auth(
    const Fido2PinState* state,
    uint32_t now_ms,
    uint64_t pin_protocol,
    const uint8_t* msg,
    size_t msg_len,
    const uint8_t* pin_auth,
    size_t pin_auth_len,
    const char* rp_id,
    uint64_t required_perm);

bool fido2_pin_derive_protocol_keys(
    const Fido2PinState* state,
    uint64_t protocol,
    const uint8_t peer_x[FIDO2_PUBLIC_KEY_LEN],
    const uint8_t peer_y[FIDO2_PUBLIC_KEY_LEN],
    uint8_t aes_key[32],
    uint8_t hmac_key[32]);

bool fido2_pin_decrypt_with_protocol(
    uint64_t protocol,
    const uint8_t aes_key[32],
    const uint8_t* enc,
    size_t enc_len,
    uint8_t* plain,
    size_t* plain_len);

bool fido2_pin_encrypt_with_protocol(
    uint64_t protocol,
    const uint8_t aes_key[32],
    const uint8_t* plain,
    size_t plain_len,
    uint8_t* enc,
    size_t enc_capacity,
    size_t* enc_len);
