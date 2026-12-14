/*
 * Cryptographic primitives for FIDO2/CTAP2 backed by mbedTLS and Flipper enclave.
 * Adapted from ZeroFIDO (https://github.com/MinorGlitch/zerofido, commit 358ef94)
 * Copyright (C) 2026 Alex Stoyanov
 * Licensed under GPL-3.0-or-later.
 */

#include "crypto.h"

#include <string.h>

#include <mbedtls/aes.h>
#include <mbedtls/ecdh.h>
#include <mbedtls/ecdsa.h>
#include <mbedtls/ecp.h>
#include <mbedtls/md.h>
#include <mbedtls/platform_util.h>
#include <mbedtls/sha256.h>

#ifndef U2F_HOST_TEST
#include <furi.h>
#include <furi_hal.h>
#include <furi_hal_random.h>
#else
#include <stdio.h>
#include <stdlib.h>
#endif

static int fido2_mbedtls_rng(void* ctx, unsigned char* out, size_t len) {
    (void)ctx;
    fido2_crypto_random(out, len);
    return 0;
}

void fido2_crypto_secure_zero(void* data, size_t size) {
    if(data && size > 0) {
        mbedtls_platform_zeroize(data, size);
    }
}

bool fido2_crypto_constant_time_equal(const uint8_t* left, const uint8_t* right, size_t size) {
    if(!left || !right) return false;
    uint8_t diff = 0;
    for(size_t i = 0; i < size; i++) {
        diff |= left[i] ^ right[i];
    }
    return diff == 0;
}

void fido2_crypto_random(uint8_t* out, size_t len) {
    if(!out || len == 0) return;
#ifndef U2F_HOST_TEST
    furi_hal_random_fill_buf(out, len);
#else
    FILE* f = fopen("/dev/urandom", "rb");
    if(f) {
        size_t got = fread(out, 1, len, f);
        fclose(f);
        if(got == len) return;
    }
    for(size_t i = 0; i < len; i++) {
        out[i] = (uint8_t)(rand() & 0xFF);
    }
#endif
}

void fido2_crypto_sha256(const uint8_t* data, size_t size, uint8_t out[32]) {
    mbedtls_sha256_context ctx;
    mbedtls_sha256_init(&ctx);
    mbedtls_sha256_starts(&ctx, 0);
    if(data && size > 0) {
        mbedtls_sha256_update(&ctx, data, size);
    }
    mbedtls_sha256_finish(&ctx, out);
    mbedtls_sha256_free(&ctx);
}

void fido2_crypto_sha256_concat(
    const uint8_t* first,
    size_t first_size,
    const uint8_t* second,
    size_t second_size,
    uint8_t out[32]) {
    mbedtls_sha256_context ctx;
    mbedtls_sha256_init(&ctx);
    mbedtls_sha256_starts(&ctx, 0);
    if(first && first_size > 0) {
        mbedtls_sha256_update(&ctx, first, first_size);
    }
    if(second && second_size > 0) {
        mbedtls_sha256_update(&ctx, second, second_size);
    }
    mbedtls_sha256_finish(&ctx, out);
    mbedtls_sha256_free(&ctx);
}

bool fido2_crypto_hmac_sha256_parts(
    const uint8_t* key,
    size_t key_len,
    const uint8_t* first,
    size_t first_size,
    const uint8_t* second,
    size_t second_size,
    uint8_t out[32]) {
    if(!key || !out) return false;
    const mbedtls_md_info_t* info = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    if(!info) return false;

    mbedtls_md_context_t ctx;
    mbedtls_md_init(&ctx);
    bool ok =
        mbedtls_md_setup(&ctx, info, 1) == 0 && mbedtls_md_hmac_starts(&ctx, key, key_len) == 0 &&
        (!first || first_size == 0 || mbedtls_md_hmac_update(&ctx, first, first_size) == 0) &&
        (!second || second_size == 0 || mbedtls_md_hmac_update(&ctx, second, second_size) == 0) &&
        mbedtls_md_hmac_finish(&ctx, out) == 0;
    mbedtls_md_free(&ctx);
    return ok;
}

bool fido2_crypto_hmac_sha256(
    const uint8_t* key,
    size_t key_len,
    const uint8_t* data,
    size_t size,
    uint8_t out[32]) {
    return fido2_crypto_hmac_sha256_parts(key, key_len, data, size, NULL, 0, out);
}

bool fido2_crypto_hkdf_sha256(
    const uint8_t* salt,
    size_t salt_len,
    const uint8_t* ikm,
    size_t ikm_len,
    const uint8_t* info,
    size_t info_len,
    uint8_t out[32]) {
    if(!ikm || ikm_len == 0 || !out) return false;
    uint8_t zero_salt[32] = {0};
    const uint8_t* use_salt = (salt && salt_len > 0) ? salt : zero_salt;
    size_t use_salt_len = (salt && salt_len > 0) ? salt_len : sizeof(zero_salt);

    uint8_t prk[32];
    uint8_t counter = 1;
    bool ok = fido2_crypto_hmac_sha256(use_salt, use_salt_len, ikm, ikm_len, prk) &&
              fido2_crypto_hmac_sha256_parts(prk, sizeof(prk), info, info_len, &counter, 1, out);
    fido2_crypto_secure_zero(prk, sizeof(prk));
    return ok;
}

bool fido2_crypto_aes256_cbc_encrypt(
    const uint8_t key[32],
    const uint8_t iv[16],
    const uint8_t* input,
    uint8_t* output,
    size_t size) {
    if(!key || !iv || !input || !output || size == 0 || (size % 16U) != 0) return false;
    uint8_t iv_copy[16];
    memcpy(iv_copy, iv, 16);

    mbedtls_aes_context ctx;
    mbedtls_aes_init(&ctx);
    bool ok = mbedtls_aes_setkey_enc(&ctx, key, 256) == 0 &&
              mbedtls_aes_crypt_cbc(&ctx, MBEDTLS_AES_ENCRYPT, size, iv_copy, input, output) == 0;
    mbedtls_aes_free(&ctx);
    fido2_crypto_secure_zero(iv_copy, sizeof(iv_copy));
    return ok;
}

bool fido2_crypto_aes256_cbc_decrypt(
    const uint8_t key[32],
    const uint8_t iv[16],
    const uint8_t* input,
    uint8_t* output,
    size_t size) {
    if(!key || !iv || !input || !output || size == 0 || (size % 16U) != 0) return false;
    uint8_t iv_copy[16];
    memcpy(iv_copy, iv, 16);

    mbedtls_aes_context ctx;
    mbedtls_aes_init(&ctx);
    bool ok = mbedtls_aes_setkey_dec(&ctx, key, 256) == 0 &&
              mbedtls_aes_crypt_cbc(&ctx, MBEDTLS_AES_DECRYPT, size, iv_copy, input, output) == 0;
    mbedtls_aes_free(&ctx);
    fido2_crypto_secure_zero(iv_copy, sizeof(iv_copy));
    return ok;
}

static bool fido2_ecp_point_to_xy(
    const mbedtls_ecp_group* grp,
    const mbedtls_ecp_point* Q,
    uint8_t x[FIDO2_PUBLIC_KEY_LEN],
    uint8_t y[FIDO2_PUBLIC_KEY_LEN]) {
    uint8_t uncompressed[65];
    size_t olen = 0;
    if(mbedtls_ecp_point_write_binary(
           grp, Q, MBEDTLS_ECP_PF_UNCOMPRESSED, &olen, uncompressed, sizeof(uncompressed)) != 0 ||
       olen != 65 || uncompressed[0] != 0x04) {
        return false;
    }
    memcpy(x, uncompressed + 1, FIDO2_PUBLIC_KEY_LEN);
    memcpy(y, uncompressed + 1 + FIDO2_PUBLIC_KEY_LEN, FIDO2_PUBLIC_KEY_LEN);
    return true;
}

bool fido2_crypto_p256_generate_keypair(
    uint8_t private_key[FIDO2_PRIVATE_KEY_LEN],
    uint8_t public_x[FIDO2_PUBLIC_KEY_LEN],
    uint8_t public_y[FIDO2_PUBLIC_KEY_LEN]) {
    if(!private_key || !public_x || !public_y) return false;

    mbedtls_ecp_group grp;
    mbedtls_mpi d;
    mbedtls_ecp_point Q;
    mbedtls_ecp_group_init(&grp);
    mbedtls_mpi_init(&d);
    mbedtls_ecp_point_init(&Q);

    bool ok = mbedtls_ecp_group_load(&grp, MBEDTLS_ECP_DP_SECP256R1) == 0 &&
              mbedtls_ecp_gen_keypair(&grp, &d, &Q, fido2_mbedtls_rng, NULL) == 0 &&
              mbedtls_mpi_write_binary(&d, private_key, FIDO2_PRIVATE_KEY_LEN) == 0 &&
              fido2_ecp_point_to_xy(&grp, &Q, public_x, public_y);

    mbedtls_ecp_point_free(&Q);
    mbedtls_mpi_free(&d);
    mbedtls_ecp_group_free(&grp);
    if(!ok) fido2_crypto_secure_zero(private_key, FIDO2_PRIVATE_KEY_LEN);
    return ok;
}

bool fido2_crypto_p256_compute_public(
    const uint8_t private_key[FIDO2_PRIVATE_KEY_LEN],
    uint8_t public_x[FIDO2_PUBLIC_KEY_LEN],
    uint8_t public_y[FIDO2_PUBLIC_KEY_LEN]) {
    if(!private_key || !public_x || !public_y) return false;

    mbedtls_ecp_group grp;
    mbedtls_mpi d;
    mbedtls_ecp_point Q;
    mbedtls_ecp_group_init(&grp);
    mbedtls_mpi_init(&d);
    mbedtls_ecp_point_init(&Q);

    bool ok = mbedtls_ecp_group_load(&grp, MBEDTLS_ECP_DP_SECP256R1) == 0 &&
              mbedtls_mpi_read_binary(&d, private_key, FIDO2_PRIVATE_KEY_LEN) == 0 &&
              mbedtls_ecp_check_privkey(&grp, &d) == 0 &&
              mbedtls_ecp_mul(&grp, &Q, &d, &grp.G, fido2_mbedtls_rng, NULL) == 0 &&
              fido2_ecp_point_to_xy(&grp, &Q, public_x, public_y);

    mbedtls_ecp_point_free(&Q);
    mbedtls_mpi_free(&d);
    mbedtls_ecp_group_free(&grp);
    return ok;
}

bool fido2_crypto_p256_public_valid(
    const uint8_t public_x[FIDO2_PUBLIC_KEY_LEN],
    const uint8_t public_y[FIDO2_PUBLIC_KEY_LEN]) {
    if(!public_x || !public_y) return false;

    uint8_t buf[65];
    buf[0] = 0x04;
    memcpy(buf + 1, public_x, FIDO2_PUBLIC_KEY_LEN);
    memcpy(buf + 1 + FIDO2_PUBLIC_KEY_LEN, public_y, FIDO2_PUBLIC_KEY_LEN);

    mbedtls_ecp_group grp;
    mbedtls_ecp_point Q;
    mbedtls_ecp_group_init(&grp);
    mbedtls_ecp_point_init(&Q);

    bool ok = mbedtls_ecp_group_load(&grp, MBEDTLS_ECP_DP_SECP256R1) == 0 &&
              mbedtls_ecp_point_read_binary(&grp, &Q, buf, sizeof(buf)) == 0 &&
              mbedtls_ecp_check_pubkey(&grp, &Q) == 0;

    mbedtls_ecp_point_free(&Q);
    mbedtls_ecp_group_free(&grp);
    return ok;
}

bool fido2_crypto_p256_ecdh_raw(
    const Fido2P256KeyAgreement* key,
    const uint8_t peer_x[FIDO2_PUBLIC_KEY_LEN],
    const uint8_t peer_y[FIDO2_PUBLIC_KEY_LEN],
    uint8_t out[32]) {
    if(!key || !peer_x || !peer_y || !out) return false;

    uint8_t buf[65];
    buf[0] = 0x04;
    memcpy(buf + 1, peer_x, FIDO2_PUBLIC_KEY_LEN);
    memcpy(buf + 1 + FIDO2_PUBLIC_KEY_LEN, peer_y, FIDO2_PUBLIC_KEY_LEN);

    mbedtls_ecp_group grp;
    mbedtls_ecp_point Q;
    mbedtls_mpi d;
    mbedtls_mpi z;
    mbedtls_ecp_group_init(&grp);
    mbedtls_ecp_point_init(&Q);
    mbedtls_mpi_init(&d);
    mbedtls_mpi_init(&z);

    bool ok = mbedtls_ecp_group_load(&grp, MBEDTLS_ECP_DP_SECP256R1) == 0 &&
              mbedtls_ecp_point_read_binary(&grp, &Q, buf, sizeof(buf)) == 0 &&
              mbedtls_ecp_check_pubkey(&grp, &Q) == 0 &&
              mbedtls_mpi_read_binary(&d, key->private_key, FIDO2_PRIVATE_KEY_LEN) == 0 &&
              mbedtls_ecp_check_privkey(&grp, &d) == 0 &&
              mbedtls_ecdh_compute_shared(&grp, &z, &Q, &d, fido2_mbedtls_rng, NULL) == 0 &&
              mbedtls_mpi_write_binary(&z, out, 32) == 0;

    mbedtls_mpi_free(&z);
    mbedtls_mpi_free(&d);
    mbedtls_ecp_point_free(&Q);
    mbedtls_ecp_group_free(&grp);
    if(!ok) fido2_crypto_secure_zero(out, 32);
    return ok;
}

static size_t fido2_der_encode_int(uint8_t* der, const uint8_t* val, size_t val_len) {
    der[0] = 0x02;
    size_t len = 2;
    while(val_len > 1 && val[0] == 0) {
        ++val;
        --val_len;
    }
    if(val[0] > 0x7F) {
        der[len++] = 0x00;
    }
    memcpy(der + len, val, val_len);
    len += val_len;
    der[1] = (uint8_t)(len - 2);
    return len;
}

bool fido2_crypto_p256_sign_hash_der(
    const uint8_t private_key[FIDO2_PRIVATE_KEY_LEN],
    const uint8_t hash[32],
    uint8_t* out,
    size_t out_capacity,
    size_t* out_len) {
    if(!private_key || !hash || !out || !out_len || out_capacity < 72) return false;

    uint8_t r_bin[32];
    uint8_t s_bin[32];
    mbedtls_ecp_group grp;
    mbedtls_mpi r;
    mbedtls_mpi s;
    mbedtls_mpi d;
    mbedtls_ecp_group_init(&grp);
    mbedtls_mpi_init(&r);
    mbedtls_mpi_init(&s);
    mbedtls_mpi_init(&d);

    bool ok = mbedtls_ecp_group_load(&grp, MBEDTLS_ECP_DP_SECP256R1) == 0 &&
              mbedtls_mpi_read_binary(&d, private_key, FIDO2_PRIVATE_KEY_LEN) == 0 &&
              mbedtls_ecp_check_privkey(&grp, &d) == 0 &&
              mbedtls_ecdsa_sign(&grp, &r, &s, &d, hash, 32, fido2_mbedtls_rng, NULL) == 0 &&
              mbedtls_mpi_write_binary(&r, r_bin, 32) == 0 &&
              mbedtls_mpi_write_binary(&s, s_bin, 32) == 0;

    mbedtls_mpi_free(&d);
    mbedtls_mpi_free(&s);
    mbedtls_mpi_free(&r);
    mbedtls_ecp_group_free(&grp);

    if(!ok) return false;

    uint8_t der[72];
    der[0] = 0x30;
    size_t len = 2;
    len += fido2_der_encode_int(der + len, r_bin, 32);
    len += fido2_der_encode_int(der + len, s_bin, 32);
    der[1] = (uint8_t)(len - 2);

    if(len > out_capacity) return false;
    memcpy(out, der, len);
    *out_len = len;
    return true;
}

bool fido2_crypto_p256_sign_msg_der(
    const uint8_t private_key[FIDO2_PRIVATE_KEY_LEN],
    const uint8_t* msg,
    size_t msg_len,
    uint8_t* out,
    size_t out_capacity,
    size_t* out_len) {
    uint8_t hash[32];
    fido2_crypto_sha256(msg, msg_len, hash);
    bool ok = fido2_crypto_p256_sign_hash_der(private_key, hash, out, out_capacity, out_len);
    fido2_crypto_secure_zero(hash, sizeof(hash));
    return ok;
}

bool fido2_crypto_p256_sign_parts_der(
    const uint8_t private_key[FIDO2_PRIVATE_KEY_LEN],
    const uint8_t* first,
    size_t first_len,
    const uint8_t* second,
    size_t second_len,
    uint8_t* out,
    size_t out_capacity,
    size_t* out_len) {
    uint8_t hash[32];
    fido2_crypto_sha256_concat(first, first_len, second, second_len, hash);
    bool ok = fido2_crypto_p256_sign_hash_der(private_key, hash, out, out_capacity, out_len);
    fido2_crypto_secure_zero(hash, sizeof(hash));
    return ok;
}

#ifdef U2F_HOST_TEST
static const uint8_t host_test_enclave_key[32] = {
    0x46, 0x6C, 0x69, 0x70, 0x77, 0x61, 0x72, 0x65, 0x54, 0x65, 0x73, 0x74, 0x45, 0x6E, 0x63, 0x6C,
    0x61, 0x76, 0x65, 0x4B, 0x65, 0x79, 0x30, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39,
};
static uint32_t host_test_enclave_seal_count = 0;

void fido2_crypto_test_reset_enclave_seal_count(void) {
    host_test_enclave_seal_count = 0;
}

uint32_t fido2_crypto_test_get_enclave_seal_count(void) {
    return host_test_enclave_seal_count;
}
#endif

bool fido2_crypto_enclave_ensure(void) {
#ifndef U2F_HOST_TEST
    return furi_hal_crypto_enclave_ensure_key(FURI_HAL_CRYPTO_ENCLAVE_UNIQUE_KEY_SLOT);
#else
    return true;
#endif
}

bool fido2_crypto_enclave_seal(
    const uint8_t iv[FIDO2_WRAP_IV_LEN],
    const uint8_t* plain,
    uint8_t* sealed,
    size_t len) {
    if(!iv || !plain || !sealed || len == 0 || (len % 16U) != 0) return false;
#ifndef U2F_HOST_TEST
    if(!furi_hal_crypto_enclave_load_key(FURI_HAL_CRYPTO_ENCLAVE_UNIQUE_KEY_SLOT, iv)) {
        return false;
    }
    bool ok = furi_hal_crypto_encrypt(plain, sealed, len);
    furi_hal_crypto_enclave_unload_key(FURI_HAL_CRYPTO_ENCLAVE_UNIQUE_KEY_SLOT);
    return ok;
#else
    host_test_enclave_seal_count++;
    return fido2_crypto_aes256_cbc_encrypt(host_test_enclave_key, iv, plain, sealed, len);
#endif
}

bool fido2_crypto_enclave_unseal(
    const uint8_t iv[FIDO2_WRAP_IV_LEN],
    const uint8_t* sealed,
    uint8_t* plain,
    size_t len) {
    if(!iv || !sealed || !plain || len == 0 || (len % 16U) != 0) return false;
#ifndef U2F_HOST_TEST
    if(!furi_hal_crypto_enclave_load_key(FURI_HAL_CRYPTO_ENCLAVE_UNIQUE_KEY_SLOT, iv)) {
        return false;
    }
    bool ok = furi_hal_crypto_decrypt(sealed, plain, len);
    furi_hal_crypto_enclave_unload_key(FURI_HAL_CRYPTO_ENCLAVE_UNIQUE_KEY_SLOT);
    return ok;
#else
    return fido2_crypto_aes256_cbc_decrypt(host_test_enclave_key, iv, sealed, plain, len);
#endif
}
