/*
 * Cryptographic primitives for FIDO2/CTAP2 backed by mbedTLS and Flipper enclave.
 * Adapted from ZeroFIDO (https://github.com/MinorGlitch/zerofido, commit 358ef94)
 * Copyright (C) 2026 Alex Stoyanov
 * Licensed under GPL-3.0-or-later.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "types.h"

void fido2_crypto_secure_zero(void* data, size_t size);
bool fido2_crypto_constant_time_equal(const uint8_t* left, const uint8_t* right, size_t size);
void fido2_crypto_random(uint8_t* out, size_t len);

void fido2_crypto_sha256(const uint8_t* data, size_t size, uint8_t out[32]);
void fido2_crypto_sha256_concat(
    const uint8_t* first,
    size_t first_size,
    const uint8_t* second,
    size_t second_size,
    uint8_t out[32]);

bool fido2_crypto_hmac_sha256(
    const uint8_t* key,
    size_t key_len,
    const uint8_t* data,
    size_t size,
    uint8_t out[32]);

bool fido2_crypto_hmac_sha256_parts(
    const uint8_t* key,
    size_t key_len,
    const uint8_t* first,
    size_t first_size,
    const uint8_t* second,
    size_t second_size,
    uint8_t out[32]);

bool fido2_crypto_hkdf_sha256(
    const uint8_t* salt,
    size_t salt_len,
    const uint8_t* ikm,
    size_t ikm_len,
    const uint8_t* info,
    size_t info_len,
    uint8_t out[32]);

bool fido2_crypto_aes256_cbc_encrypt(
    const uint8_t key[32],
    const uint8_t iv[16],
    const uint8_t* input,
    uint8_t* output,
    size_t size);

bool fido2_crypto_aes256_cbc_decrypt(
    const uint8_t key[32],
    const uint8_t iv[16],
    const uint8_t* input,
    uint8_t* output,
    size_t size);

bool fido2_crypto_p256_generate_keypair(
    uint8_t private_key[FIDO2_PRIVATE_KEY_LEN],
    uint8_t public_x[FIDO2_PUBLIC_KEY_LEN],
    uint8_t public_y[FIDO2_PUBLIC_KEY_LEN]);

bool fido2_crypto_p256_compute_public(
    const uint8_t private_key[FIDO2_PRIVATE_KEY_LEN],
    uint8_t public_x[FIDO2_PUBLIC_KEY_LEN],
    uint8_t public_y[FIDO2_PUBLIC_KEY_LEN]);

bool fido2_crypto_p256_public_valid(
    const uint8_t public_x[FIDO2_PUBLIC_KEY_LEN],
    const uint8_t public_y[FIDO2_PUBLIC_KEY_LEN]);

bool fido2_crypto_p256_ecdh_raw(
    const Fido2P256KeyAgreement* key,
    const uint8_t peer_x[FIDO2_PUBLIC_KEY_LEN],
    const uint8_t peer_y[FIDO2_PUBLIC_KEY_LEN],
    uint8_t out[32]);

bool fido2_crypto_p256_sign_hash_der(
    const uint8_t private_key[FIDO2_PRIVATE_KEY_LEN],
    const uint8_t hash[32],
    uint8_t* out,
    size_t out_capacity,
    size_t* out_len);

bool fido2_crypto_p256_sign_msg_der(
    const uint8_t private_key[FIDO2_PRIVATE_KEY_LEN],
    const uint8_t* msg,
    size_t msg_len,
    uint8_t* out,
    size_t out_capacity,
    size_t* out_len);

bool fido2_crypto_p256_sign_parts_der(
    const uint8_t private_key[FIDO2_PRIVATE_KEY_LEN],
    const uint8_t* first,
    size_t first_len,
    const uint8_t* second,
    size_t second_len,
    uint8_t* out,
    size_t out_capacity,
    size_t* out_len);

bool fido2_crypto_enclave_ensure(void);
bool fido2_crypto_enclave_seal(
    const uint8_t iv[FIDO2_WRAP_IV_LEN],
    const uint8_t* plain,
    uint8_t* sealed,
    size_t len);
bool fido2_crypto_enclave_unseal(
    const uint8_t iv[FIDO2_WRAP_IV_LEN],
    const uint8_t* sealed,
    uint8_t* plain,
    size_t len);

#ifdef U2F_HOST_TEST
void fido2_crypto_test_reset_enclave_seal_count(void);
uint32_t fido2_crypto_test_get_enclave_seal_count(void);
#endif
