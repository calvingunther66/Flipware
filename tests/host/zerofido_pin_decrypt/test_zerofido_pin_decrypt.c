#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <mbedtls/aes.h>

#include "ctap/extensions/hmac_secret.h"
#include "pin/protocol.h"
#include "zerofido_cbor.h"
#include "zerofido_crypto.h"

static size_t g_aes_decrypt_calls = 0;

void furi_hal_random_fill_buf(uint8_t* buf, size_t len) {
    for(size_t i = 0; i < len; ++i) {
        buf[i] = (uint8_t)(0xA0U + (i & 0x3FU));
    }
}

void zf_crypto_secure_zero(void* data, size_t size) {
    volatile uint8_t* ptr = data;
    if(!ptr) {
        return;
    }
    while(size-- > 0U) {
        *ptr++ = 0;
    }
}

bool zf_crypto_constant_time_equal(const uint8_t* left, const uint8_t* right, size_t size) {
    if(!left || !right) {
        return false;
    }
    uint8_t diff = 0;
    for(size_t i = 0; i < size; ++i) {
        diff |= (uint8_t)(left[i] ^ right[i]);
    }
    return diff == 0U;
}

bool zf_crypto_hmac_sha256_parts_with_scratch(
    ZfHmacSha256Scratch* scratch,
    const uint8_t* key,
    size_t key_len,
    const uint8_t* first,
    size_t first_size,
    const uint8_t* second,
    size_t second_size,
    uint8_t out[32]) {
    return zf_hmac_sha256_parts_with_scratch(
        scratch, key, key_len, first, first_size, second, second_size, out);
}

bool zf_crypto_hkdf_sha256(
    const uint8_t* salt,
    size_t salt_len,
    const uint8_t* ikm,
    size_t ikm_len,
    const uint8_t* info,
    size_t info_len,
    uint8_t out[32]) {
    return zf_hkdf_sha256(salt, salt_len, ikm, ikm_len, info, info_len, out);
}

static bool host_aes256_cbc(
    const uint8_t key[32],
    const uint8_t iv[16],
    const uint8_t* input,
    uint8_t* output,
    size_t size,
    int mode) {
    if(!key || !iv || !input || !output || size == 0U || (size % 16U) != 0U) {
        return false;
    }
    mbedtls_aes_context ctx;
    uint8_t iv_copy[16];
    memcpy(iv_copy, iv, sizeof(iv_copy));
    mbedtls_aes_init(&ctx);
    int rc = (mode == MBEDTLS_AES_ENCRYPT) ? mbedtls_aes_setkey_enc(&ctx, key, 256) :
                                             mbedtls_aes_setkey_dec(&ctx, key, 256);
    if(rc == 0) {
        rc = mbedtls_aes_crypt_cbc(&ctx, mode, size, iv_copy, input, output);
    }
    mbedtls_aes_free(&ctx);
    return rc == 0;
}

bool zf_crypto_aes256_cbc_encrypt(
    const uint8_t key[32],
    const uint8_t iv[16],
    const uint8_t* input,
    uint8_t* output,
    size_t size) {
    return host_aes256_cbc(key, iv, input, output, size, MBEDTLS_AES_ENCRYPT);
}

bool zf_crypto_aes256_cbc_decrypt(
    const uint8_t key[32],
    const uint8_t iv[16],
    const uint8_t* input,
    uint8_t* output,
    size_t size) {
    g_aes_decrypt_calls++;
    return host_aes256_cbc(key, iv, input, output, size, MBEDTLS_AES_DECRYPT);
}

bool zf_crypto_aes256_cbc_zero_iv_encrypt(
    const uint8_t key[32],
    const uint8_t* input,
    uint8_t* output,
    size_t size) {
    const uint8_t iv[16] = {0};
    return host_aes256_cbc(key, iv, input, output, size, MBEDTLS_AES_ENCRYPT);
}

bool zf_crypto_aes256_cbc_zero_iv_decrypt(
    const uint8_t key[32],
    const uint8_t* input,
    uint8_t* output,
    size_t size) {
    const uint8_t iv[16] = {0};
    g_aes_decrypt_calls++;
    return host_aes256_cbc(key, iv, input, output, size, MBEDTLS_AES_DECRYPT);
}

bool zf_crypto_ecdh_raw_secret(
    const ZfP256KeyAgreementKey* key,
    const uint8_t peer_x[ZF_PUBLIC_KEY_LEN],
    const uint8_t peer_y[ZF_PUBLIC_KEY_LEN],
    uint8_t out[32]) {
    if(!key || !peer_x || !peer_y || !out) {
        return false;
    }
    ZfSha256Context sha;
    zf_sha256_init(&sha);
    zf_sha256_update(&sha, key->private_key, sizeof(key->private_key));
    zf_sha256_update(&sha, peer_x, ZF_PUBLIC_KEY_LEN);
    zf_sha256_update(&sha, peer_y, ZF_PUBLIC_KEY_LEN);
    zf_sha256_finish(&sha, out);
    return true;
}

bool zf_crypto_ecdh_shared_secret(
    const ZfP256KeyAgreementKey* key,
    const uint8_t peer_x[ZF_PUBLIC_KEY_LEN],
    const uint8_t peer_y[ZF_PUBLIC_KEY_LEN],
    uint8_t out[32]) {
    uint8_t raw[32];
    if(!zf_crypto_ecdh_raw_secret(key, peer_x, peer_y, raw)) {
        return false;
    }
    ZfSha256Context sha;
    zf_sha256_init(&sha);
    zf_sha256_update(&sha, raw, sizeof(raw));
    zf_sha256_finish(&sha, out);
    return true;
}

static bool is_all_byte(const uint8_t* buf, size_t len, uint8_t value) {
    for(size_t i = 0; i < len; ++i) {
        if(buf[i] != value) {
            return false;
        }
    }
    return true;
}

static void init_test_keys(uint8_t keys[ZF_PIN_PROTOCOL_KEYS_LEN]) {
    for(size_t i = 0; i < ZF_PIN_PROTOCOL_KEYS_LEN; ++i) {
        keys[i] = (uint8_t)(0x11U + i);
    }
}

static void test_decrypt_capacity_and_alignment(void) {
    uint8_t keys[ZF_PIN_PROTOCOL_KEYS_LEN];
    init_test_keys(keys);

    uint8_t plain_in[80];
    for(size_t i = 0; i < sizeof(plain_in); ++i) {
        plain_in[i] = (uint8_t)(0x30U + i);
    }

    uint8_t ct_v1[80];
    size_t ct_v1_len = 0;
    assert(zf_pin_protocol_encrypt(
        ZF_PIN_PROTOCOL_V1, keys, plain_in, 80U, ct_v1, sizeof(ct_v1), &ct_v1_len));
    assert(ct_v1_len == 80U);

    uint8_t ct_v2[96];
    size_t ct_v2_len = 0;
    assert(zf_pin_protocol_encrypt(
        ZF_PIN_PROTOCOL_V2, keys, plain_in, 80U, ct_v2, sizeof(ct_v2), &ct_v2_len));
    assert(ct_v2_len == 96U);

    /* V1 ciphertext exceeding plaintext_capacity must fail without writing output or calling AES. */
    uint8_t* exact_buf = malloc(64U);
    assert(exact_buf != NULL);
    memset(exact_buf, 0xCC, 64U);
    size_t out_len = 0x5555U;
    g_aes_decrypt_calls = 0;
    assert(
        !zf_pin_protocol_decrypt(ZF_PIN_PROTOCOL_V1, keys, ct_v1, 80U, exact_buf, 64U, &out_len));
    assert(g_aes_decrypt_calls == 0U);
    assert(out_len == 0x5555U);
    assert(is_all_byte(exact_buf, 64U, 0xCC));

    /* V2 ciphertext whose plaintext (80B) exceeds plaintext_capacity (64B) must fail cleanly. */
    g_aes_decrypt_calls = 0;
    assert(
        !zf_pin_protocol_decrypt(ZF_PIN_PROTOCOL_V2, keys, ct_v2, 96U, exact_buf, 64U, &out_len));
    assert(g_aes_decrypt_calls == 0U);
    assert(out_len == 0x5555U);
    assert(is_all_byte(exact_buf, 64U, 0xCC));

    /* Zero-length, non-block-aligned, and unsupported-protocol inputs must fail before AES. */
    const size_t bad_v1_lens[] = {0U, 1U, 15U, 17U, 31U};
    for(size_t i = 0; i < sizeof(bad_v1_lens) / sizeof(bad_v1_lens[0]); ++i) {
        g_aes_decrypt_calls = 0;
        assert(!zf_pin_protocol_decrypt(
            ZF_PIN_PROTOCOL_V1, keys, ct_v1, bad_v1_lens[i], exact_buf, 64U, &out_len));
        assert(g_aes_decrypt_calls == 0U);
        assert(out_len == 0x5555U);
        assert(is_all_byte(exact_buf, 64U, 0xCC));
    }

    const size_t bad_v2_lens[] = {0U, 15U, 16U, 17U, 31U, 33U};
    for(size_t i = 0; i < sizeof(bad_v2_lens) / sizeof(bad_v2_lens[0]); ++i) {
        g_aes_decrypt_calls = 0;
        assert(!zf_pin_protocol_decrypt(
            ZF_PIN_PROTOCOL_V2, keys, ct_v2, bad_v2_lens[i], exact_buf, 64U, &out_len));
        assert(g_aes_decrypt_calls == 0U);
        assert(out_len == 0x5555U);
        assert(is_all_byte(exact_buf, 64U, 0xCC));
    }

    g_aes_decrypt_calls = 0;
    assert(!zf_pin_protocol_decrypt(3U, keys, ct_v1, 32U, exact_buf, 64U, &out_len));
    assert(g_aes_decrypt_calls == 0U);
    assert(
        !zf_pin_protocol_decrypt(ZF_PIN_PROTOCOL_V1, NULL, ct_v1, 32U, exact_buf, 64U, &out_len));
    assert(
        !zf_pin_protocol_decrypt(ZF_PIN_PROTOCOL_V1, keys, NULL, 32U, exact_buf, 64U, &out_len));
    assert(!zf_pin_protocol_decrypt(ZF_PIN_PROTOCOL_V1, keys, ct_v1, 32U, NULL, 64U, &out_len));
    assert(!zf_pin_protocol_decrypt(ZF_PIN_PROTOCOL_V1, keys, ct_v1, 32U, exact_buf, 64U, NULL));
    assert(g_aes_decrypt_calls == 0U);

    /* Valid V1 and V2 round-trips succeed at exact capacity. */
    const size_t valid_plain_lens[] = {16U, 32U, 64U};
    for(size_t i = 0; i < sizeof(valid_plain_lens) / sizeof(valid_plain_lens[0]); ++i) {
        size_t len = valid_plain_lens[i];
        uint8_t enc[80];
        size_t enc_len = 0;
        uint8_t* dec = malloc(len);
        assert(dec != NULL);

        assert(zf_pin_protocol_encrypt(
            ZF_PIN_PROTOCOL_V1, keys, plain_in, len, enc, sizeof(enc), &enc_len));
        assert(enc_len == len);
        size_t dec_len = 0;
        assert(
            zf_pin_protocol_decrypt(ZF_PIN_PROTOCOL_V1, keys, enc, enc_len, dec, len, &dec_len));
        assert(dec_len == len);
        assert(memcmp(dec, plain_in, len) == 0);

        assert(zf_pin_protocol_encrypt(
            ZF_PIN_PROTOCOL_V2, keys, plain_in, len, enc, sizeof(enc), &enc_len));
        assert(enc_len == len + ZF_PIN_PROTOCOL2_IV_LEN);
        dec_len = 0;
        assert(
            zf_pin_protocol_decrypt(ZF_PIN_PROTOCOL_V2, keys, enc, enc_len, dec, len, &dec_len));
        assert(dec_len == len);
        assert(memcmp(dec, plain_in, len) == 0);

        free(dec);
    }

    free(exact_buf);
}

static void build_hmac_secret_request(
    const ZfClientPinState* pin_state,
    uint64_t pin_protocol,
    const uint8_t* salt_enc,
    size_t salt_enc_len,
    ZfAssertionRequestData* request) {
    memset(request, 0, sizeof(*request));
    request->has_hmac_secret = true;
    request->hmac_secret_has_pin_protocol = true;
    request->hmac_secret_pin_protocol = pin_protocol;
    for(size_t i = 0; i < ZF_PUBLIC_KEY_LEN; ++i) {
        request->hmac_secret_platform_x[i] = (uint8_t)(0x40U + i);
        request->hmac_secret_platform_y[i] = (uint8_t)(0x80U + i);
    }
    assert(salt_enc_len <= sizeof(request->hmac_secret_salt_enc));
    memcpy(request->hmac_secret_salt_enc, salt_enc, salt_enc_len);
    request->hmac_secret_salt_enc_len = salt_enc_len;

    uint8_t keys[ZF_PIN_PROTOCOL_KEYS_LEN];
    assert(zf_pin_protocol_derive_keys(
        pin_state,
        pin_protocol,
        request->hmac_secret_platform_x,
        request->hmac_secret_platform_y,
        keys));

    ZfHmacSha256Scratch hmac_scratch;
    uint8_t full_hmac[32];
    assert(zf_crypto_hmac_sha256_parts_with_scratch(
        &hmac_scratch,
        zf_pin_protocol_hmac_key(keys),
        32U,
        request->hmac_secret_salt_enc,
        request->hmac_secret_salt_enc_len,
        NULL,
        0U,
        full_hmac));
    size_t auth_len = zf_pin_protocol_auth_len(pin_protocol);
    memcpy(request->hmac_secret_salt_auth, full_hmac, auth_len);
    request->hmac_secret_salt_auth_len = auth_len;
}

static void test_hmac_secret_bounds_and_roundtrip(void) {
    ZfClientPinState pin_state;
    memset(&pin_state, 0, sizeof(pin_state));
    for(size_t i = 0; i < ZF_PRIVATE_KEY_LEN; ++i) {
        pin_state.key_agreement.private_key[i] = (uint8_t)(0x21U + i);
    }

    ZfCredentialRecord record;
    memset(&record, 0, sizeof(record));
    record.hmac_secret = true;
    for(size_t i = 0; i < ZF_HMAC_SECRET_LEN; ++i) {
        record.hmac_secret_without_uv[i] = (uint8_t)(0x50U + i);
        record.hmac_secret_with_uv[i] = (uint8_t)(0x90U + i);
    }

    /* Regression test: 80-byte V1 saltEnc with valid saltAuth must not overflow salt_plain. */
    uint8_t salt_enc_80[80];
    for(size_t i = 0; i < sizeof(salt_enc_80); ++i) {
        salt_enc_80[i] = (uint8_t)(0xE0U ^ i);
    }

    ZfAssertionRequestData req;
    build_hmac_secret_request(&pin_state, ZF_PIN_PROTOCOL_V1, salt_enc_80, 80U, &req);

    ZfHmacSecretScratch scratch;
    uint8_t out[128];
    size_t out_len = 0x1234U;
    g_aes_decrypt_calls = 0;
    uint8_t status = zf_ctap_hmac_secret_build_extension(
        &pin_state, &req, &record, true, &scratch, out, sizeof(out), &out_len);
    assert(status == ZF_CTAP_ERR_INVALID_PARAMETER);
    assert(out_len == 0U);
    assert(g_aes_decrypt_calls == 0U);
    assert(is_all_byte((const uint8_t*)&scratch, sizeof(scratch), 0x00));

    /* Other invalid protocol-specific lengths must also be rejected before decryption. */
    const struct {
        uint64_t protocol;
        size_t salt_enc_len;
    } invalid_cases[] = {
        {ZF_PIN_PROTOCOL_V1, 0U},
        {ZF_PIN_PROTOCOL_V1, 16U},
        {ZF_PIN_PROTOCOL_V1, 48U},
        {ZF_PIN_PROTOCOL_V1, 80U},
        {ZF_PIN_PROTOCOL_V2, 0U},
        {ZF_PIN_PROTOCOL_V2, 16U},
        {ZF_PIN_PROTOCOL_V2, 32U},
        {ZF_PIN_PROTOCOL_V2, 64U},
    };
    for(size_t i = 0; i < sizeof(invalid_cases) / sizeof(invalid_cases[0]); ++i) {
        build_hmac_secret_request(
            &pin_state,
            invalid_cases[i].protocol,
            salt_enc_80,
            invalid_cases[i].salt_enc_len,
            &req);
        g_aes_decrypt_calls = 0;
        status = zf_ctap_hmac_secret_build_extension(
            &pin_state, &req, &record, false, &scratch, out, sizeof(out), &out_len);
        assert(status == ZF_CTAP_ERR_INVALID_PARAMETER);
        assert(out_len == 0U);
        assert(g_aes_decrypt_calls == 0U);
        assert(is_all_byte((const uint8_t*)&scratch, sizeof(scratch), 0x00));
    }

    /* Valid V1 (32B, 64B) and V2 (48B, 80B) saltEnc requests must still succeed. */
    const uint64_t protocols[] = {ZF_PIN_PROTOCOL_V1, ZF_PIN_PROTOCOL_V2};
    const size_t salt_lens[] = {32U, 64U};
    uint8_t salts[64];
    for(size_t i = 0; i < sizeof(salts); ++i) {
        salts[i] = (uint8_t)(0x70U + i);
    }

    for(size_t p = 0; p < 2U; ++p) {
        uint64_t proto = protocols[p];
        uint8_t keys[ZF_PIN_PROTOCOL_KEYS_LEN];
        uint8_t platform_x[ZF_PUBLIC_KEY_LEN];
        uint8_t platform_y[ZF_PUBLIC_KEY_LEN];
        for(size_t i = 0; i < ZF_PUBLIC_KEY_LEN; ++i) {
            platform_x[i] = (uint8_t)(0x40U + i);
            platform_y[i] = (uint8_t)(0x80U + i);
        }
        assert(zf_pin_protocol_derive_keys(&pin_state, proto, platform_x, platform_y, keys));

        for(size_t s = 0; s < 2U; ++s) {
            size_t salt_len = salt_lens[s];
            uint8_t salt_enc[80];
            size_t salt_enc_len = 0;
            assert(zf_pin_protocol_encrypt(
                proto, keys, salts, salt_len, salt_enc, sizeof(salt_enc), &salt_enc_len));
            build_hmac_secret_request(&pin_state, proto, salt_enc, salt_enc_len, &req);

            out_len = 0;
            status = zf_ctap_hmac_secret_build_extension(
                &pin_state, &req, &record, true, &scratch, out, sizeof(out), &out_len);
            assert(status == ZF_CTAP_SUCCESS);
            assert(out_len > 0U);
            assert(is_all_byte((const uint8_t*)&scratch, sizeof(scratch), 0x00));
        }
    }
}

int main(void) {
    test_decrypt_capacity_and_alignment();
    test_hmac_secret_bounds_and_roundtrip();
    puts("zerofido_pin_decrypt: ok");
    return 0;
}
