#include "ctap2/attestation.h"
#include "ctap2/cbor.h"
#include "ctap2/crypto.h"
#include "ctap2/ctap2.h"
#include "ctap2/pin.h"
#include "store/passkey_store.h"

#include <assert.h>
#include <dirent.h>
#include <mbedtls/ecdsa.h>
#include <mbedtls/ecp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct {
    uint32_t counter;
    uint32_t now_ms;
    Fido2ApprovalResult next_approval;
    uint8_t legacy_device_key[32];
} TestCtx;

static Fido2ApprovalResult test_approval_cb(
    Fido2PromptType type,
    const char* rp_id,
    const char* account,
    void* context) {
    (void)type;
    (void)rp_id;
    (void)account;
    TestCtx* ctx = context;
    return ctx->next_approval;
}

static uint32_t test_counter_next_cb(void* context) {
    TestCtx* ctx = context;
    return ++ctx->counter;
}

static bool test_legacy_derive_cb(
    const uint8_t* handle,
    size_t handle_len,
    const uint8_t app_id_hash[32],
    uint8_t out_priv_key[32],
    void* context) {
    TestCtx* ctx = context;
    const uint8_t* hash = NULL;
    const uint8_t* nonce = NULL;
    if(handle_len == 65) {
        if(handle[0] != 64) return false;
        hash = handle + 1;
        nonce = handle + 33;
    } else if(handle_len == 64) {
        hash = handle;
        nonce = handle + 32;
    } else {
        return false;
    }

    uint8_t priv[32];
    uint8_t mac[32];
    if(!fido2_crypto_hmac_sha256_parts(
           ctx->legacy_device_key, 32, app_id_hash, 32, nonce, 32, priv))
        return false;
    if(!fido2_crypto_hmac_sha256_parts(
           ctx->legacy_device_key, 32, priv, 32, app_id_hash, 32, mac))
        return false;
    if(!fido2_crypto_constant_time_equal(hash, mac, 32)) return false;
    memcpy(out_priv_key, priv, 32);
    return true;
}

static uint32_t test_now_ms_cb(void* context) {
    TestCtx* ctx = context;
    return ctx->now_ms;
}

static bool verify_p256_der_sig(
    const uint8_t pub_x[32],
    const uint8_t pub_y[32],
    const uint8_t* msg1,
    size_t msg1_len,
    const uint8_t* msg2,
    size_t msg2_len,
    const uint8_t* sig_der,
    size_t sig_len) {
    uint8_t hash[32];
    fido2_crypto_sha256_concat(msg1, msg1_len, msg2, msg2_len, hash);

    uint8_t pub_buf[65];
    pub_buf[0] = 0x04;
    memcpy(pub_buf + 1, pub_x, 32);
    memcpy(pub_buf + 33, pub_y, 32);

    mbedtls_ecdsa_context ctx;
    mbedtls_ecdsa_init(&ctx);
    bool ok = mbedtls_ecp_group_load(&ctx.MBEDTLS_PRIVATE(grp), MBEDTLS_ECP_DP_SECP256R1) == 0 &&
              mbedtls_ecp_point_read_binary(
                  &ctx.MBEDTLS_PRIVATE(grp), &ctx.MBEDTLS_PRIVATE(Q), pub_buf, sizeof(pub_buf)) ==
                  0 &&
              mbedtls_ecdsa_read_signature(&ctx, hash, sizeof(hash), sig_der, sig_len) == 0;
    mbedtls_ecdsa_free(&ctx);
    return ok;
}

static void make_legacy_handle(
    const uint8_t device_key[32],
    const uint8_t app_id_hash[32],
    const uint8_t nonce[32],
    uint8_t out_handle65[65],
    uint8_t out_pub_x[32],
    uint8_t out_pub_y[32]) {
    uint8_t priv[32];
    uint8_t hash[32];
    assert(fido2_crypto_hmac_sha256_parts(device_key, 32, app_id_hash, 32, nonce, 32, priv));
    assert(fido2_crypto_hmac_sha256_parts(device_key, 32, priv, 32, app_id_hash, 32, hash));
    assert(fido2_crypto_p256_compute_public(priv, out_pub_x, out_pub_y));
    out_handle65[0] = 64;
    memcpy(out_handle65 + 1, hash, 32);
    memcpy(out_handle65 + 33, nonce, 32);
}

static void test_cbor_codec(void) {
    uint8_t buf[256];
    Fido2CborEncoder enc;
    assert(fido2_cbor_encoder_init(&enc, buf, sizeof(buf)));
    assert(fido2_cbor_encode_map(&enc, 3));
    assert(fido2_cbor_encode_text(&enc, "num") && fido2_cbor_encode_int(&enc, -7));
    assert(fido2_cbor_encode_text(&enc, "flag") && fido2_cbor_encode_bool(&enc, true));
    assert(fido2_cbor_encode_text(&enc, "arr") && fido2_cbor_encode_array(&enc, 2));
    assert(fido2_cbor_encode_uint(&enc, 1000) && fido2_cbor_encode_bytes(&enc, (const uint8_t*)"ab", 2));

    Fido2CborCursor cur;
    fido2_cbor_cursor_init(&cur, buf, fido2_cbor_encoder_size(&enc));
    size_t pairs = 0;
    assert(fido2_cbor_read_map_start(&cur, &pairs) && pairs == 3);

    const uint8_t* t = NULL;
    size_t tl = 0;
    int64_t iv = 0;
    bool bv = false;
    assert(fido2_cbor_read_text_ptr(&cur, &t, &tl) && tl == 3);
    assert(fido2_cbor_read_int(&cur, &iv) && iv == -7);
    assert(fido2_cbor_read_text_ptr(&cur, &t, &tl) && tl == 4);
    assert(fido2_cbor_read_bool(&cur, &bv) && bv == true);
    assert(fido2_cbor_read_text_ptr(&cur, &t, &tl) && tl == 3);
    assert(fido2_cbor_skip(&cur));
    assert(cur.ptr == cur.end);

    /* Non-minimal uint (0x18 0x05) must be rejected */
    const uint8_t non_minimal[] = {0x18, 0x05};
    fido2_cbor_cursor_init(&cur, non_minimal, sizeof(non_minimal));
    uint64_t uv = 0;
    assert(!fido2_cbor_read_uint(&cur, &uv));

    /* Invalid UTF-8 text must be rejected */
    const uint8_t bad_utf8[] = {0x62, 0xFF, 0xFE};
    fido2_cbor_cursor_init(&cur, bad_utf8, sizeof(bad_utf8));
    assert(!fido2_cbor_read_text_ptr(&cur, &t, &tl));
}

static size_t build_make_cred_req(
    uint8_t* out,
    size_t cap,
    const uint8_t client_hash[32],
    const char* rp_id,
    const uint8_t* user_id,
    size_t user_id_len,
    const char* user_name,
    bool rk,
    const uint8_t* exclude_id,
    size_t exclude_len,
    const uint8_t* pin_auth,
    size_t pin_auth_len,
    uint64_t pin_proto,
    bool packed_att) {
    Fido2CborEncoder enc;
    assert(fido2_cbor_encoder_init(&enc, out + 1, cap - 1));
    out[0] = Fido2CmdMakeCredential;
    size_t pairs = 5U + (exclude_id ? 1U : 0U) + (pin_auth ? 2U : 0U) + (packed_att ? 1U : 0U);
    assert(fido2_cbor_encode_map(&enc, pairs));
    assert(fido2_cbor_encode_uint(&enc, 0x01) && fido2_cbor_encode_bytes(&enc, client_hash, 32));
    assert(fido2_cbor_encode_uint(&enc, 0x02) && fido2_cbor_encode_map(&enc, 1) &&
           fido2_cbor_encode_text(&enc, "id") && fido2_cbor_encode_text(&enc, rp_id));
    assert(fido2_cbor_encode_uint(&enc, 0x03) && fido2_cbor_encode_map(&enc, 2) &&
           fido2_cbor_encode_text(&enc, "id") &&
           fido2_cbor_encode_bytes(&enc, user_id, user_id_len) &&
           fido2_cbor_encode_text(&enc, "name") && fido2_cbor_encode_text(&enc, user_name));
    assert(fido2_cbor_encode_uint(&enc, 0x04) && fido2_cbor_encode_array(&enc, 1) &&
           fido2_cbor_encode_map(&enc, 2) && fido2_cbor_encode_text(&enc, "type") &&
           fido2_cbor_encode_text(&enc, "public-key") && fido2_cbor_encode_text(&enc, "alg") &&
           fido2_cbor_encode_int(&enc, -7));
    if(exclude_id) {
        assert(fido2_cbor_encode_uint(&enc, 0x05) && fido2_cbor_encode_array(&enc, 1) &&
               fido2_cbor_encode_map(&enc, 2) && fido2_cbor_encode_text(&enc, "type") &&
               fido2_cbor_encode_text(&enc, "public-key") &&
               fido2_cbor_encode_text(&enc, "id") &&
               fido2_cbor_encode_bytes(&enc, exclude_id, exclude_len));
    }
    assert(fido2_cbor_encode_uint(&enc, 0x07) && fido2_cbor_encode_map(&enc, 1) &&
           fido2_cbor_encode_text(&enc, "rk") && fido2_cbor_encode_bool(&enc, rk));
    if(pin_auth) {
        assert(fido2_cbor_encode_uint(&enc, 0x08) &&
               fido2_cbor_encode_bytes(&enc, pin_auth, pin_auth_len));
        assert(fido2_cbor_encode_uint(&enc, 0x09) && fido2_cbor_encode_uint(&enc, pin_proto));
    }
    if(packed_att) {
        assert(fido2_cbor_encode_uint(&enc, 0x0A) && fido2_cbor_encode_array(&enc, 1) &&
               fido2_cbor_encode_text(&enc, "packed"));
    }
    return 1U + fido2_cbor_encoder_size(&enc);
}

static size_t build_get_assert_req(
    uint8_t* out,
    size_t cap,
    const char* rp_id,
    const uint8_t client_hash[32],
    const uint8_t* allow_id,
    size_t allow_len,
    const char* opt_appid,
    const uint8_t* pin_auth,
    size_t pin_auth_len,
    uint64_t pin_proto) {
    Fido2CborEncoder enc;
    assert(fido2_cbor_encoder_init(&enc, out + 1, cap - 1));
    out[0] = Fido2CmdGetAssertion;
    size_t pairs = 2U + (allow_id ? 1U : 0U) + (opt_appid ? 1U : 0U) + (pin_auth ? 2U : 0U);
    assert(fido2_cbor_encode_map(&enc, pairs));
    assert(fido2_cbor_encode_uint(&enc, 0x01) && fido2_cbor_encode_text(&enc, rp_id));
    assert(fido2_cbor_encode_uint(&enc, 0x02) && fido2_cbor_encode_bytes(&enc, client_hash, 32));
    if(allow_id) {
        assert(fido2_cbor_encode_uint(&enc, 0x03) && fido2_cbor_encode_array(&enc, 1) &&
               fido2_cbor_encode_map(&enc, 2) && fido2_cbor_encode_text(&enc, "type") &&
               fido2_cbor_encode_text(&enc, "public-key") &&
               fido2_cbor_encode_text(&enc, "id") &&
               fido2_cbor_encode_bytes(&enc, allow_id, allow_len));
    }
    if(opt_appid) {
        assert(fido2_cbor_encode_uint(&enc, 0x04) && fido2_cbor_encode_map(&enc, 1) &&
               fido2_cbor_encode_text(&enc, "appid") && fido2_cbor_encode_text(&enc, opt_appid));
    }
    if(pin_auth) {
        assert(fido2_cbor_encode_uint(&enc, 0x06) &&
               fido2_cbor_encode_bytes(&enc, pin_auth, pin_auth_len));
        assert(fido2_cbor_encode_uint(&enc, 0x07) && fido2_cbor_encode_uint(&enc, pin_proto));
    }
    return 1U + fido2_cbor_encoder_size(&enc);
}

static void test_ctap2_full_flow(void) {
    char tmp_dir[] = "/tmp/flipware_u2f_test_XXXXXX";
    assert(mkdtemp(tmp_dir) != NULL);

    TestCtx ctx = {.counter = 0, .now_ms = 1000, .next_approval = Fido2ApprovalApproved};
    memset(ctx.legacy_device_key, 0x42, sizeof(ctx.legacy_device_key));

    Fido2Engine engine;
    assert(fido2_engine_init(
        &engine,
        tmp_dir,
        test_approval_cb,
        test_counter_next_cb,
        test_legacy_derive_cb,
        NULL,
        test_now_ms_cb,
        &ctx));

    uint8_t req[1024];
    uint8_t resp[1100];

    /* 1. getInfo */
    req[0] = Fido2CmdGetInfo;
    size_t rlen = fido2_engine_handle_cbor(&engine, req, 1, resp, sizeof(resp));
    assert(rlen > 1 && resp[0] == FIDO2_OK);
    Fido2CborCursor cur;
    fido2_cbor_cursor_init(&cur, resp + 1, rlen - 1);
    size_t mp = 0;
    assert(fido2_cbor_read_map_start(&cur, &mp) && mp == 7);

    /* 2. makeCredential (rk=true, none attestation) */
    uint8_t cdh[32];
    memset(cdh, 0xAA, sizeof(cdh));
    const uint8_t uid1[] = {1, 2, 3, 4};
    size_t qlen = build_make_cred_req(
        req, sizeof(req), cdh, "example.com", uid1, sizeof(uid1), "alice@example.com", true, NULL,
        0, NULL, 0, 0, false);
    rlen = fido2_engine_handle_cbor(&engine, req, qlen, resp, sizeof(resp));
    assert(rlen > 1 && resp[0] == FIDO2_OK);
    assert(ctx.counter == 1);
    assert(engine.store.count == 1);

    /* Verify no .tmp files remain in store dir */
    DIR* d = opendir(tmp_dir);
    assert(d != NULL);
    struct dirent* ent;
    int pk_count = 0;
    while((ent = readdir(d)) != NULL) {
        size_t nl = strlen(ent->d_name);
        if(nl > 4 && strcmp(ent->d_name + nl - 4, ".tmp") == 0) assert(0);
        if(nl > 3 && strcmp(ent->d_name + nl - 3, ".pk") == 0) pk_count++;
    }
    closedir(d);
    assert(pk_count == 1);

    /* 3. makeCredential with packed attestation */
    const uint8_t uid2[] = {5, 6, 7, 8};
    qlen = build_make_cred_req(
        req, sizeof(req), cdh, "example.com", uid2, sizeof(uid2), "bob@example.com", true, NULL,
        0, NULL, 0, 0, true);
    rlen = fido2_engine_handle_cbor(&engine, req, qlen, resp, sizeof(resp));
    assert(rlen > 1 && resp[0] == FIDO2_OK);
    assert(ctx.counter == 2);
    assert(engine.store.count == 2);

    /* 4. excludeList rejects existing credential */
    qlen = build_make_cred_req(
        req,
        sizeof(req),
        cdh,
        "example.com",
        uid1,
        sizeof(uid1),
        "alice@example.com",
        true,
        engine.store.entries[0].credential_id,
        engine.store.entries[0].credential_id_len,
        NULL,
        0,
        0,
        false);
    rlen = fido2_engine_handle_cbor(&engine, req, qlen, resp, sizeof(resp));
    assert(rlen == 1 && resp[0] == FIDO2_ERR_CREDENTIAL_EXCLUDED);

    /* 5. getAssertion (discoverable, 2 credentials -> getNextAssertion) */
    qlen = build_get_assert_req(req, sizeof(req), "example.com", cdh, NULL, 0, NULL, NULL, 0, 0);
    rlen = fido2_engine_handle_cbor(&engine, req, qlen, resp, sizeof(resp));
    assert(rlen > 1 && resp[0] == FIDO2_OK);
    assert(ctx.counter == 3);

    req[0] = Fido2CmdGetNextAssertion;
    rlen = fido2_engine_handle_cbor(&engine, req, 1, resp, sizeof(resp));
    assert(rlen > 1 && resp[0] == FIDO2_OK);
    assert(ctx.counter == 4);

    /* Queue exhausted */
    rlen = fido2_engine_handle_cbor(&engine, req, 1, resp, sizeof(resp));
    assert(rlen == 1 && resp[0] == FIDO2_ERR_NOT_ALLOWED);

    /* 6. Legacy 65-byte and 64-byte U2F handles over CTAP2 (direct & appid extension) */
    uint8_t appid_hash[32];
    fido2_crypto_sha256((const uint8_t*)"https://legacy.example/u2f", 26, appid_hash);
    uint8_t nonce[32];
    memset(nonce, 0x77, sizeof(nonce));
    uint8_t legacy_h65[65];
    uint8_t lpub_x[32], lpub_y[32];
    make_legacy_handle(ctx.legacy_device_key, appid_hash, nonce, legacy_h65, lpub_x, lpub_y);

    /* 65-byte handle with appid extension */
    qlen = build_get_assert_req(
        req,
        sizeof(req),
        "legacy.example",
        cdh,
        legacy_h65,
        sizeof(legacy_h65),
        "https://legacy.example/u2f",
        NULL,
        0,
        0);
    rlen = fido2_engine_handle_cbor(&engine, req, qlen, resp, sizeof(resp));
    assert(rlen > 1 && resp[0] == FIDO2_OK);
    assert(ctx.counter == 5);

    /* Parse authData and signature from resp and verify ECDSA signature */
    fido2_cbor_cursor_init(&cur, resp + 1, rlen - 1);
    assert(fido2_cbor_read_map_start(&cur, &mp) && mp == 3);
    const uint8_t* ad = NULL;
    size_t ad_len = 0;
    const uint8_t* sig = NULL;
    size_t sig_len = 0;
    for(size_t i = 0; i < mp; i++) {
        uint64_t k = 0;
        assert(fido2_cbor_read_uint(&cur, &k));
        if(k == 0x02)
            assert(fido2_cbor_read_bytes_ptr(&cur, &ad, &ad_len));
        else if(k == 0x03)
            assert(fido2_cbor_read_bytes_ptr(&cur, &sig, &sig_len));
        else
            assert(fido2_cbor_skip(&cur));
    }
    assert(ad_len == 37 && memcmp(ad, appid_hash, 32) == 0);
    assert(verify_p256_der_sig(lpub_x, lpub_y, ad, ad_len, cdh, 32, sig, sig_len));

    /* 64-byte raw handle (without length prefix) */
    qlen = build_get_assert_req(
        req,
        sizeof(req),
        "legacy.example",
        cdh,
        legacy_h65 + 1,
        64,
        "https://legacy.example/u2f",
        NULL,
        0,
        0);
    rlen = fido2_engine_handle_cbor(&engine, req, qlen, resp, sizeof(resp));
    assert(rlen > 1 && resp[0] == FIDO2_OK);
    assert(ctx.counter == 6);

    /* Wrong appid -> NO_CREDENTIALS */
    qlen = build_get_assert_req(
        req, sizeof(req), "evil.example", cdh, legacy_h65, sizeof(legacy_h65), NULL, NULL, 0, 0);
    rlen = fido2_engine_handle_cbor(&engine, req, qlen, resp, sizeof(resp));
    assert(rlen == 1 && resp[0] == FIDO2_ERR_NO_CREDENTIALS);

    /* 7. clientPIN Protocol 2: setPIN + getPinToken + makeCredential with pinAuth */
    uint8_t plat_priv[32], plat_x[32], plat_y[32];
    assert(fido2_crypto_p256_generate_keypair(plat_priv, plat_x, plat_y));
    Fido2P256KeyAgreement plat_ka = {.public_x = {0}, .public_y = {0}};
    memcpy(plat_ka.private_key, plat_priv, 32);
    memcpy(plat_ka.public_x, plat_x, 32);
    memcpy(plat_ka.public_y, plat_y, 32);

    /* Derive shared protocol 2 keys against authenticator's keyAgreement */
    uint8_t raw_z[32];
    assert(fido2_crypto_p256_ecdh_raw(
        &plat_ka, engine.pin.key_agreement.public_x, engine.pin.key_agreement.public_y, raw_z));
    uint8_t hmac_key[32], aes_key[32];
    assert(fido2_crypto_hkdf_sha256(
        NULL, 0, raw_z, 32, (const uint8_t*)"CTAP2 HMAC key", 14, hmac_key));
    assert(fido2_crypto_hkdf_sha256(
        NULL, 0, raw_z, 32, (const uint8_t*)"CTAP2 AES key", 13, aes_key));

    uint8_t padded_pin[64] = {0};
    memcpy(padded_pin, "1234", 4);
    uint8_t new_pin_enc[80];
    size_t new_pin_enc_len = 0;
    assert(fido2_pin_encrypt_with_protocol(
        FIDO2_PIN_PROTOCOL_V2, aes_key, padded_pin, 64, new_pin_enc, sizeof(new_pin_enc),
        &new_pin_enc_len));
    uint8_t set_pin_auth[32];
    assert(fido2_crypto_hmac_sha256(hmac_key, 32, new_pin_enc, new_pin_enc_len, set_pin_auth));

    Fido2CborEncoder penc;
    assert(fido2_cbor_encoder_init(&penc, req + 1, sizeof(req) - 1));
    req[0] = Fido2CmdClientPin;
    assert(fido2_cbor_encode_map(&penc, 5));
    assert(fido2_cbor_encode_uint(&penc, 0x01) &&
           fido2_cbor_encode_uint(&penc, FIDO2_PIN_PROTOCOL_V2));
    assert(fido2_cbor_encode_uint(&penc, 0x02) && fido2_cbor_encode_uint(&penc, 0x03));
    assert(fido2_cbor_encode_uint(&penc, 0x03) &&
           fido2_cbor_encode_p256_cose_key(&penc, -25, plat_x, 32, plat_y, 32));
    assert(fido2_cbor_encode_uint(&penc, 0x04) &&
           fido2_cbor_encode_bytes(&penc, set_pin_auth, 32));
    assert(fido2_cbor_encode_uint(&penc, 0x05) &&
           fido2_cbor_encode_bytes(&penc, new_pin_enc, new_pin_enc_len));
    rlen = fido2_engine_handle_cbor(&engine, req, 1 + fido2_cbor_encoder_size(&penc), resp, sizeof(resp));
    assert(rlen == 1 && resp[0] == FIDO2_OK);
    assert(fido2_pin_is_set(&engine.pin));

    /* makeCredential without PIN must now fail with PIN_REQUIRED */
    qlen = build_make_cred_req(
        req, sizeof(req), cdh, "pin.example", uid1, sizeof(uid1), "carol", true, NULL, 0, NULL, 0,
        0, false);
    rlen = fido2_engine_handle_cbor(&engine, req, qlen, resp, sizeof(resp));
    assert(rlen == 1 && resp[0] == FIDO2_ERR_PIN_REQUIRED);

    /* Get PIN token via subcommand 0x09 (permissions MC|GA) */
    uint8_t pin_hash[16];
    uint8_t full_hash[32];
    fido2_crypto_sha256((const uint8_t*)"1234", 4, full_hash);
    memcpy(pin_hash, full_hash, 16);
    uint8_t pin_hash_enc[32];
    size_t pin_hash_enc_len = 0;
    assert(fido2_pin_encrypt_with_protocol(
        FIDO2_PIN_PROTOCOL_V2, aes_key, pin_hash, 16, pin_hash_enc, sizeof(pin_hash_enc),
        &pin_hash_enc_len));

    assert(fido2_cbor_encoder_init(&penc, req + 1, sizeof(req) - 1));
    req[0] = Fido2CmdClientPin;
    assert(fido2_cbor_encode_map(&penc, 5));
    assert(fido2_cbor_encode_uint(&penc, 0x01) &&
           fido2_cbor_encode_uint(&penc, FIDO2_PIN_PROTOCOL_V2));
    assert(fido2_cbor_encode_uint(&penc, 0x02) && fido2_cbor_encode_uint(&penc, 0x09));
    assert(fido2_cbor_encode_uint(&penc, 0x03) &&
           fido2_cbor_encode_p256_cose_key(&penc, -25, plat_x, 32, plat_y, 32));
    assert(fido2_cbor_encode_uint(&penc, 0x06) &&
           fido2_cbor_encode_bytes(&penc, pin_hash_enc, pin_hash_enc_len));
    assert(fido2_cbor_encode_uint(&penc, 0x09) &&
           fido2_cbor_encode_uint(&penc, FIDO2_PIN_PERM_MC | FIDO2_PIN_PERM_GA));
    rlen = fido2_engine_handle_cbor(&engine, req, 1 + fido2_cbor_encoder_size(&penc), resp, sizeof(resp));
    assert(rlen > 1 && resp[0] == FIDO2_OK);

    fido2_cbor_cursor_init(&cur, resp + 1, rlen - 1);
    assert(fido2_cbor_read_map_start(&cur, &mp) && mp == 1);
    uint64_t tk = 0;
    const uint8_t* enc_tok = NULL;
    size_t enc_tok_len = 0;
    assert(fido2_cbor_read_uint(&cur, &tk) && tk == 0x02);
    assert(fido2_cbor_read_bytes_ptr(&cur, &enc_tok, &enc_tok_len));
    uint8_t pin_token[32];
    size_t pin_token_len = 0;
    assert(fido2_pin_decrypt_with_protocol(
        FIDO2_PIN_PROTOCOL_V2, aes_key, enc_tok, enc_tok_len, pin_token, &pin_token_len));
    assert(pin_token_len == 32);

    uint8_t mc_pin_auth[32];
    assert(fido2_crypto_hmac_sha256(pin_token, 32, cdh, 32, mc_pin_auth));
    qlen = build_make_cred_req(
        req, sizeof(req), cdh, "pin.example", uid1, sizeof(uid1), "carol", true, NULL, 0,
        mc_pin_auth, 32, FIDO2_PIN_PROTOCOL_V2, false);
    rlen = fido2_engine_handle_cbor(&engine, req, qlen, resp, sizeof(resp));
    assert(rlen > 1 && resp[0] == FIDO2_OK);
    assert(ctx.counter == 7);

    /* 8. Reload store from disk and verify 3 credentials persisted */
    Fido2CredentialStore reloaded;
    assert(passkey_store_init(&reloaded, tmp_dir));
    assert(reloaded.count == 3);

    /* 9. Reset rule: >10s fails with NOT_ALLOWED; <=10s succeeds */
    ctx.now_ms = 20000;
    req[0] = Fido2CmdReset;
    rlen = fido2_engine_handle_cbor(&engine, req, 1, resp, sizeof(resp));
    assert(rlen == 1 && resp[0] == FIDO2_ERR_NOT_ALLOWED);

    ctx.now_ms = 5000;
    rlen = fido2_engine_handle_cbor(&engine, req, 1, resp, sizeof(resp));
    assert(rlen == 1 && resp[0] == FIDO2_OK);
    assert(engine.store.count == 0);
    assert(!fido2_pin_is_set(&engine.pin));

    fido2_engine_deinit(&engine);
}

int main(void) {
    test_cbor_codec();
    test_ctap2_full_flow();
    printf("u2f_ctap2 host tests passed!\n");
    return 0;
}
