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
    char seq[16];
    Fido2ApprovalResult res;
    int calls;
} TestUvCtx;

typedef struct {
    uint32_t counter;
    uint32_t now_ms;
    Fido2ApprovalResult next_approval;
    int approval_calls;
    uint8_t legacy_device_key[32];
    TestUvCtx* uv_ctx;
} TestCtx;

static Fido2ApprovalResult test_uv_input_cb(
    const char* rp_id,
    uint8_t retries_left,
    bool retry_warning,
    char* out_seq,
    size_t out_seq_cap,
    void* context) {
    (void)rp_id;
    (void)retries_left;
    (void)retry_warning;
    TestCtx* ctx = context;
    TestUvCtx* uv = ctx->uv_ctx;
    uv->calls++;
    if(uv->res != Fido2ApprovalApproved) return uv->res;
    memset(out_seq, 0, out_seq_cap);
    strncpy(out_seq, uv->seq, out_seq_cap - 1);
    return Fido2ApprovalApproved;
}

static Fido2ApprovalResult
    test_approval_cb(Fido2PromptType type, const char* rp_id, const char* account, void* context) {
    (void)type;
    (void)rp_id;
    (void)account;
    TestCtx* ctx = context;
    ctx->approval_calls++;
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
    if(!fido2_crypto_hmac_sha256_parts(ctx->legacy_device_key, 32, priv, 32, app_id_hash, 32, mac))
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
    assert(
        fido2_cbor_encode_uint(&enc, 1000) &&
        fido2_cbor_encode_bytes(&enc, (const uint8_t*)"ab", 2));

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
    assert(
        fido2_cbor_encode_uint(&enc, 0x02) && fido2_cbor_encode_map(&enc, 1) &&
        fido2_cbor_encode_text(&enc, "id") && fido2_cbor_encode_text(&enc, rp_id));
    assert(
        fido2_cbor_encode_uint(&enc, 0x03) && fido2_cbor_encode_map(&enc, 2) &&
        fido2_cbor_encode_text(&enc, "id") &&
        fido2_cbor_encode_bytes(&enc, user_id, user_id_len) &&
        fido2_cbor_encode_text(&enc, "name") && fido2_cbor_encode_text(&enc, user_name));
    assert(
        fido2_cbor_encode_uint(&enc, 0x04) && fido2_cbor_encode_array(&enc, 1) &&
        fido2_cbor_encode_map(&enc, 2) && fido2_cbor_encode_text(&enc, "type") &&
        fido2_cbor_encode_text(&enc, "public-key") && fido2_cbor_encode_text(&enc, "alg") &&
        fido2_cbor_encode_int(&enc, -7));
    if(exclude_id) {
        assert(
            fido2_cbor_encode_uint(&enc, 0x05) && fido2_cbor_encode_array(&enc, 1) &&
            fido2_cbor_encode_map(&enc, 2) && fido2_cbor_encode_text(&enc, "type") &&
            fido2_cbor_encode_text(&enc, "public-key") && fido2_cbor_encode_text(&enc, "id") &&
            fido2_cbor_encode_bytes(&enc, exclude_id, exclude_len));
    }
    assert(
        fido2_cbor_encode_uint(&enc, 0x07) && fido2_cbor_encode_map(&enc, 1) &&
        fido2_cbor_encode_text(&enc, "rk") && fido2_cbor_encode_bool(&enc, rk));
    if(pin_auth) {
        assert(
            fido2_cbor_encode_uint(&enc, 0x08) &&
            fido2_cbor_encode_bytes(&enc, pin_auth, pin_auth_len));
        assert(fido2_cbor_encode_uint(&enc, 0x09) && fido2_cbor_encode_uint(&enc, pin_proto));
    }
    if(packed_att) {
        assert(
            fido2_cbor_encode_uint(&enc, 0x0A) && fido2_cbor_encode_array(&enc, 1) &&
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
        assert(
            fido2_cbor_encode_uint(&enc, 0x03) && fido2_cbor_encode_array(&enc, 1) &&
            fido2_cbor_encode_map(&enc, 2) && fido2_cbor_encode_text(&enc, "type") &&
            fido2_cbor_encode_text(&enc, "public-key") && fido2_cbor_encode_text(&enc, "id") &&
            fido2_cbor_encode_bytes(&enc, allow_id, allow_len));
    }
    if(opt_appid) {
        assert(
            fido2_cbor_encode_uint(&enc, 0x04) && fido2_cbor_encode_map(&enc, 1) &&
            fido2_cbor_encode_text(&enc, "appid") && fido2_cbor_encode_text(&enc, opt_appid));
    }
    if(pin_auth) {
        assert(
            fido2_cbor_encode_uint(&enc, 0x06) &&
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
    assert(fido2_cbor_read_map_start(&cur, &mp) && mp == 11);

    /* 2. makeCredential (rk=true, none attestation) */
    uint8_t cdh[32];
    memset(cdh, 0xAA, sizeof(cdh));
    const uint8_t uid1[] = {1, 2, 3, 4};
    size_t qlen = build_make_cred_req(
        req,
        sizeof(req),
        cdh,
        "example.com",
        uid1,
        sizeof(uid1),
        "alice@example.com",
        true,
        NULL,
        0,
        NULL,
        0,
        0,
        false);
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
        req,
        sizeof(req),
        cdh,
        "example.com",
        uid2,
        sizeof(uid2),
        "bob@example.com",
        true,
        NULL,
        0,
        NULL,
        0,
        0,
        true);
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
        FIDO2_PIN_PROTOCOL_V2,
        aes_key,
        padded_pin,
        64,
        new_pin_enc,
        sizeof(new_pin_enc),
        &new_pin_enc_len));
    uint8_t set_pin_auth[32];
    assert(fido2_crypto_hmac_sha256(hmac_key, 32, new_pin_enc, new_pin_enc_len, set_pin_auth));

    Fido2CborEncoder penc;
    assert(fido2_cbor_encoder_init(&penc, req + 1, sizeof(req) - 1));
    req[0] = Fido2CmdClientPin;
    assert(fido2_cbor_encode_map(&penc, 5));
    assert(
        fido2_cbor_encode_uint(&penc, 0x01) &&
        fido2_cbor_encode_uint(&penc, FIDO2_PIN_PROTOCOL_V2));
    assert(fido2_cbor_encode_uint(&penc, 0x02) && fido2_cbor_encode_uint(&penc, 0x03));
    assert(
        fido2_cbor_encode_uint(&penc, 0x03) &&
        fido2_cbor_encode_p256_cose_key(&penc, -25, plat_x, 32, plat_y, 32));
    assert(
        fido2_cbor_encode_uint(&penc, 0x04) && fido2_cbor_encode_bytes(&penc, set_pin_auth, 32));
    assert(
        fido2_cbor_encode_uint(&penc, 0x05) &&
        fido2_cbor_encode_bytes(&penc, new_pin_enc, new_pin_enc_len));
    rlen = fido2_engine_handle_cbor(
        &engine, req, 1 + fido2_cbor_encoder_size(&penc), resp, sizeof(resp));
    assert(rlen == 1 && resp[0] == FIDO2_OK);
    assert(fido2_pin_is_set(&engine.pin));

    /* makeCredential without PIN must now fail with PIN_REQUIRED */
    qlen = build_make_cred_req(
        req,
        sizeof(req),
        cdh,
        "pin.example",
        uid1,
        sizeof(uid1),
        "carol",
        true,
        NULL,
        0,
        NULL,
        0,
        0,
        false);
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
        FIDO2_PIN_PROTOCOL_V2,
        aes_key,
        pin_hash,
        16,
        pin_hash_enc,
        sizeof(pin_hash_enc),
        &pin_hash_enc_len));

    assert(fido2_cbor_encoder_init(&penc, req + 1, sizeof(req) - 1));
    req[0] = Fido2CmdClientPin;
    assert(fido2_cbor_encode_map(&penc, 5));
    assert(
        fido2_cbor_encode_uint(&penc, 0x01) &&
        fido2_cbor_encode_uint(&penc, FIDO2_PIN_PROTOCOL_V2));
    assert(fido2_cbor_encode_uint(&penc, 0x02) && fido2_cbor_encode_uint(&penc, 0x09));
    assert(
        fido2_cbor_encode_uint(&penc, 0x03) &&
        fido2_cbor_encode_p256_cose_key(&penc, -25, plat_x, 32, plat_y, 32));
    assert(
        fido2_cbor_encode_uint(&penc, 0x06) &&
        fido2_cbor_encode_bytes(&penc, pin_hash_enc, pin_hash_enc_len));
    assert(
        fido2_cbor_encode_uint(&penc, 0x09) &&
        fido2_cbor_encode_uint(&penc, FIDO2_PIN_PERM_MC | FIDO2_PIN_PERM_GA));
    rlen = fido2_engine_handle_cbor(
        &engine, req, 1 + fido2_cbor_encoder_size(&penc), resp, sizeof(resp));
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
        FIDO2_PIN_PROTOCOL_V2,
        aes_key,
        enc_tok,
        enc_tok_len,
        pin_token,
        sizeof(pin_token),
        &pin_token_len));
    assert(pin_token_len == 32);

    uint8_t mc_pin_auth[32];
    assert(fido2_crypto_hmac_sha256(pin_token, 32, cdh, 32, mc_pin_auth));
    qlen = build_make_cred_req(
        req,
        sizeof(req),
        cdh,
        "pin.example",
        uid1,
        sizeof(uid1),
        "carol",
        true,
        NULL,
        0,
        mc_pin_auth,
        32,
        FIDO2_PIN_PROTOCOL_V2,
        false);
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

typedef struct {
    uint32_t rtc_regs[2];
    bool locked;
    uint32_t locked_notified;
} HardeningHostCtx;

static uint32_t hardening_rtc_get(uint8_t idx, void* ctx) {
    HardeningHostCtx* h = ctx;
    return h->rtc_regs[idx & 1U];
}

static void hardening_rtc_set(uint8_t idx, uint32_t value, void* ctx) {
    HardeningHostCtx* h = ctx;
    h->rtc_regs[idx & 1U] = value;
}

static bool hardening_is_locked(void* ctx) {
    HardeningHostCtx* h = ctx;
    return h->locked;
}

static void hardening_locked_notify(void* ctx) {
    HardeningHostCtx* h = ctx;
    h->locked_notified++;
}

static bool bytes_contain(const uint8_t* hay, size_t hay_len, const char* needle) {
    size_t nlen = strlen(needle);
    if(nlen == 0 || hay_len < nlen) return false;
    for(size_t i = 0; i <= hay_len - nlen; i++) {
        if(memcmp(hay + i, needle, nlen) == 0) return true;
    }
    return false;
}

static void test_store_hardening(void) {
    char base_tmpl[] = "/tmp/u2f_hard_XXXXXX";
    char* base_dir = mkdtemp(base_tmpl);
    assert(base_dir != NULL);

    char store_dir[256];
    char state_path[256];
    char state_backup_path[256];
    snprintf(store_dir, sizeof(store_dir), "%s/passkeys", base_dir);
    snprintf(state_path, sizeof(state_path), "%s/int_state.bin", base_dir);
    snprintf(state_backup_path, sizeof(state_backup_path), "%s/int_state.bak", base_dir);
    assert(mkdir(store_dir, 0700) == 0);

    HardeningHostCtx hctx = {0};
    passkey_store_set_host_test_env(state_path, hardening_rtc_get, hardening_rtc_set, &hctx);

    TestCtx ctx = {
        .counter = 0,
        .now_ms = 1000,
        .next_approval = Fido2ApprovalApproved,
    };
    memset(ctx.legacy_device_key, 0x42, 32);

    Fido2Engine engine;
    assert(fido2_engine_init(
        &engine,
        store_dir,
        test_approval_cb,
        test_counter_next_cb,
        test_legacy_derive_cb,
        NULL,
        test_now_ms_cb,
        &ctx));
    fido2_engine_set_lock_callbacks(&engine, hardening_is_locked, hardening_locked_notify);
    fido2_engine_set_lock_callbacks(&engine, hardening_is_locked, hardening_locked_notify);
    engine.cb_context = &ctx;

    /* Verify /int state file exists and is strictly < 64 bytes */
    struct stat st;
    assert(stat(state_path, &st) == 0);
    assert(st.st_size > 0 && st.st_size < 64);
    assert(hctx.rtc_regs[0] != 0);

    /* 1. Whole-record sealing + opaque random filenames */
    uint8_t req[512];
    uint8_t resp[1024];
    uint8_t cdh[32];
    memset(cdh, 0x5A, sizeof(cdh));
    uint8_t uid[8] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88};

    size_t qlen = build_make_cred_req(
        req,
        sizeof(req),
        cdh,
        "secret-rp.example",
        uid,
        sizeof(uid),
        "alice@secret-rp.example",
        true,
        NULL,
        0,
        NULL,
        0,
        0,
        false);
    size_t rlen = fido2_engine_handle_cbor(&engine, req, qlen, resp, sizeof(resp));
    assert(rlen > 1 && resp[0] == FIDO2_OK);
    assert(engine.store.count == 1);

    /* Scan store_dir: filename must be 32 hex + ".pk" (35 chars), no plaintext metadata in file */
    DIR* d = opendir(store_dir);
    assert(d != NULL);
    struct dirent* ent;
    char pk_file_path[600] = {0};
    int pk_count = 0;
    while((ent = readdir(d)) != NULL) {
        size_t nlen = strlen(ent->d_name);
        if(nlen > 3 && strcmp(ent->d_name + nlen - 3, ".pk") == 0) {
            assert(nlen == 35);
            snprintf(pk_file_path, sizeof(pk_file_path), "%s/%s", store_dir, ent->d_name);
            pk_count++;
        }
    }
    closedir(d);
    assert(pk_count == 1);

    FILE* pf = fopen(pk_file_path, "rb");
    assert(pf != NULL);
    uint8_t raw_pk[1200];
    size_t raw_len = fread(raw_pk, 1, sizeof(raw_pk), pf);
    fclose(pf);
    assert(raw_len > 64);
    assert(!bytes_contain(raw_pk, raw_len, "secret-rp.example"));
    assert(!bytes_contain(raw_pk, raw_len, "alice@secret-rp.example"));

    /* Save a backup of /int state at an older generation before advancing state */
    FILE* sf = fopen(state_path, "rb");
    assert(sf != NULL);
    uint8_t old_state_buf[64];
    size_t old_state_len = fread(old_state_buf, 1, sizeof(old_state_buf), sf);
    fclose(sf);
    FILE* bf = fopen(state_backup_path, "wb");
    assert(bf != NULL);
    assert(fwrite(old_state_buf, 1, old_state_len, bf) == old_state_len);
    fclose(bf);

    /* 2. Tamper test: flipping 1 byte of .pk file causes passkey_store_init to reject it */
    raw_pk[30] ^= 0x01;
    pf = fopen(pk_file_path, "wb");
    assert(pf != NULL);
    assert(fwrite(raw_pk, 1, raw_len, pf) == raw_len);
    fclose(pf);

    Fido2CredentialStore tampered_store;
    assert(passkey_store_init(&tampered_store, store_dir));
    assert(tampered_store.count == 0);

    /* Restore valid .pk byte */
    raw_pk[30] ^= 0x01;
    pf = fopen(pk_file_path, "wb");
    assert(pf != NULL);
    assert(fwrite(raw_pk, 1, raw_len, pf) == raw_len);
    fclose(pf);

    /* 3. Desktop lock check & always_uv */
    HardeningHostCtx lock_ctx = hctx;
    fido2_engine_set_lock_callbacks(&engine, hardening_is_locked, hardening_locked_notify);
    engine.cb_context = &lock_ctx;
    lock_ctx.locked = true;
    rlen = fido2_engine_handle_cbor(&engine, req, qlen, resp, sizeof(resp));
    assert(rlen == 1 && resp[0] == FIDO2_ERR_OPERATION_DENIED);
    assert(lock_ctx.locked_notified == 1);

    /* getInfo still succeeds while locked */
    uint8_t info_req[1] = {Fido2CmdGetInfo};
    rlen = fido2_engine_handle_cbor(&engine, info_req, 1, resp, sizeof(resp));
    assert(rlen > 1 && resp[0] == FIDO2_OK);

    lock_ctx.locked = false;
    engine.cb_context = &ctx;

    /* always_uv cannot be enabled when no PIN or Device UV PIN is set */
    assert(!fido2_engine_set_always_uv(&engine, true));
    assert(!fido2_engine_get_always_uv(&engine));

    /* Even if always_uv is forced on in persisted state, makeCredential rejects with PIN_REQUIRED */
    engine.state.always_uv = true;
    rlen = fido2_engine_handle_cbor(&engine, req, qlen, resp, sizeof(resp));
    assert(rlen == 1 && resp[0] == FIDO2_ERR_PIN_REQUIRED);
    assert(fido2_engine_set_always_uv(&engine, false));
    assert(!fido2_engine_get_always_uv(&engine));

    /* 4. Signature counter floor survives SD counter rollback */
    ctx.counter = 0; /* simulate rolled-back /ext/u2f/cnt.u2f */
    uint8_t ga_req[256];
    Fido2CborEncoder ga_enc;
    assert(fido2_cbor_encoder_init(&ga_enc, ga_req + 1, sizeof(ga_req) - 1));
    ga_req[0] = Fido2CmdGetAssertion;
    assert(fido2_cbor_encode_map(&ga_enc, 2));
    assert(
        fido2_cbor_encode_uint(&ga_enc, 0x01) &&
        fido2_cbor_encode_text(&ga_enc, "secret-rp.example"));
    assert(
        fido2_cbor_encode_uint(&ga_enc, 0x02) &&
        fido2_cbor_encode_bytes(&ga_enc, cdh, sizeof(cdh)));
    rlen = fido2_engine_handle_cbor(
        &engine, ga_req, 1 + fido2_cbor_encoder_size(&ga_enc), resp, sizeof(resp));
    assert(rlen > 1 && resp[0] == FIDO2_OK);
    assert(engine.state.counter_floor == 2);

    /* 5. Anti-rollback: restoring older /int state while RTC is newer is rejected */
    fido2_engine_deinit(&engine);
    bf = fopen(state_backup_path, "rb");
    assert(bf != NULL);
    assert(fread(old_state_buf, 1, old_state_len, bf) == old_state_len);
    fclose(bf);
    sf = fopen(state_path, "wb");
    assert(sf != NULL);
    assert(fwrite(old_state_buf, 1, old_state_len, sf) == old_state_len);
    fclose(sf);

    assert(fido2_engine_init(
        &engine,
        store_dir,
        test_approval_cb,
        test_counter_next_cb,
        test_legacy_derive_cb,
        NULL,
        test_now_ms_cb,
        &ctx));
    assert(fido2_engine_is_rollback_detected(&engine));
    assert(engine.store.count == 0);
    rlen = fido2_engine_handle_cbor(&engine, req, qlen, resp, sizeof(resp));
    assert(rlen == 1 && resp[0] == FIDO2_ERR_OPERATION_DENIED);

    /* Reset recovers cleanly */
    assert(fido2_engine_wipe_and_reset(&engine));
    assert(!fido2_engine_is_rollback_detected(&engine));

    /* Deleting /int state while RTC != 0 also triggers rollback_detected */
    fido2_engine_deinit(&engine);
    assert(unlink(state_path) == 0);
    assert(fido2_engine_init(
        &engine,
        store_dir,
        test_approval_cb,
        test_counter_next_cb,
        test_legacy_derive_cb,
        NULL,
        test_now_ms_cb,
        &ctx));
    assert(fido2_engine_is_rollback_detected(&engine));

    /* Reset recovers cleanly from missing /int state */
    assert(fido2_engine_wipe_and_reset(&engine));
    assert(!fido2_engine_is_rollback_detected(&engine));

    /* 6. Cold battery-pull (RTC == 0) re-anchors gracefully from enclave-sealed /int */
    uint32_t saved_gen = engine.state.generation;
    fido2_engine_deinit(&engine);
    hctx.rtc_regs[0] = 0;
    hctx.rtc_regs[1] = 0;
    assert(fido2_engine_init(
        &engine,
        store_dir,
        test_approval_cb,
        test_counter_next_cb,
        test_legacy_derive_cb,
        NULL,
        test_now_ms_cb,
        &ctx));
    assert(!fido2_engine_is_rollback_detected(&engine));
    assert(engine.state.generation == saved_gen);
    assert(hctx.rtc_regs[0] != 0);

    /* 7. 8-wrong-PIN permanent lockout survives reboot & SD pin.dat restore */
    assert(fido2_pin_set_plaintext(&engine.pin, store_dir, "123456") == FIDO2_OK);

    /* Save backup of pin.dat when retries == 8 to simulate SD card restore */
    char pin_path[300];
    snprintf(pin_path, sizeof(pin_path), "%s/pin.dat", store_dir);
    uint8_t pin_backup[128];
    FILE* pinf = fopen(pin_path, "rb");
    assert(pinf != NULL);
    size_t pin_backup_len = fread(pin_backup, 1, sizeof(pin_backup), pinf);
    fclose(pinf);
    assert(pin_backup_len > 0);

    for(int i = 0; i < 8; i++) {
        if(i > 0 && (i % 3) == 0) {
            fido2_engine_on_usb_connect(&engine);
        }
        uint8_t st_pin = fido2_pin_verify_plaintext(&engine.pin, store_dir, "999999");
        if(i == 7) {
            assert(st_pin == FIDO2_ERR_PIN_BLOCKED);
        } else if((i % 3) == 2) {
            assert(st_pin == FIDO2_ERR_PIN_AUTH_BLOCKED);
        } else {
            assert(st_pin == FIDO2_ERR_PIN_INVALID);
        }
    }
    assert(fido2_pin_get_retries(&engine.pin) == 0);
    assert(engine.state.pin_locked_out);

    /* Reboot + restore older pin.dat backup: lockout MUST persist */
    fido2_engine_deinit(&engine);
    pinf = fopen(pin_path, "wb");
    assert(pinf != NULL);
    assert(fwrite(pin_backup, 1, pin_backup_len, pinf) == pin_backup_len);
    fclose(pinf);
    assert(fido2_engine_init(
        &engine,
        store_dir,
        test_approval_cb,
        test_counter_next_cb,
        test_legacy_derive_cb,
        NULL,
        test_now_ms_cb,
        &ctx));
    assert(!fido2_engine_is_rollback_detected(&engine));
    assert(fido2_pin_get_retries(&engine.pin) == 0);
    assert(engine.state.pin_locked_out);
    assert(fido2_pin_set_plaintext(&engine.pin, store_dir, "654321") == FIDO2_ERR_PIN_BLOCKED);
    rlen = fido2_engine_handle_cbor(&engine, req, qlen, resp, sizeof(resp));
    assert(rlen == 1 && resp[0] == FIDO2_ERR_PIN_BLOCKED);

    /* Reboot + delete pin.dat: lockout persists AND rollback_detected blocks commands */
    fido2_engine_deinit(&engine);
    passkey_store_remove_file(store_dir, "pin.dat");
    assert(fido2_engine_init(
        &engine,
        store_dir,
        test_approval_cb,
        test_counter_next_cb,
        test_legacy_derive_cb,
        NULL,
        test_now_ms_cb,
        &ctx));
    assert(fido2_engine_is_rollback_detected(&engine));
    assert(fido2_pin_is_set(&engine.pin));
    assert(fido2_pin_get_retries(&engine.pin) == 0);
    assert(engine.state.pin_locked_out);
    assert(fido2_pin_set_plaintext(&engine.pin, store_dir, "654321") == FIDO2_ERR_PIN_BLOCKED);
    rlen = fido2_engine_handle_cbor(&engine, req, qlen, resp, sizeof(resp));
    assert(rlen == 1 && resp[0] == FIDO2_ERR_OPERATION_DENIED);

    /* Only wipe/reset clears lockout and rollback */
    assert(fido2_engine_wipe_and_reset(&engine));
    assert(!fido2_engine_is_rollback_detected(&engine));
    assert(fido2_pin_get_retries(&engine.pin) == FIDO2_PIN_RETRIES_MAX);
    assert(!engine.state.pin_locked_out);

    fido2_engine_deinit(&engine);
    passkey_store_set_host_test_env(NULL, NULL, NULL, NULL);
}

static void test_ctap21_features(void) {
    char tmp_dir[] = "/tmp/u2f_ctap21_XXXXXX";
    assert(mkdtemp(tmp_dir) != NULL);

    char state_path[256];
    snprintf(state_path, sizeof(state_path), "%s/int.state", tmp_dir);
    char store_dir[256];
    snprintf(store_dir, sizeof(store_dir), "%s/store", tmp_dir);
    assert(mkdir(store_dir, 0700) == 0);

    struct {
        uint32_t rtc[2];
    } hctx = {{0, 0}};
    /* Reuse host env with inline static-like fallback by using passkey_store_set_host_test_env */
    passkey_store_set_host_test_env(state_path, NULL, NULL, NULL);
    (void)hctx;

    TestUvCtx uv_ctx = {.seq = "UDLR", .res = Fido2ApprovalApproved, .calls = 0};
    TestCtx ctx = {
        .counter = 0,
        .now_ms = 5000,
        .next_approval = Fido2ApprovalApproved,
        .uv_ctx = &uv_ctx,
    };

    Fido2Engine engine;
    assert(fido2_engine_init(
        &engine,
        store_dir,
        test_approval_cb,
        test_counter_next_cb,
        test_legacy_derive_cb,
        NULL,
        test_now_ms_cb,
        &ctx));
    fido2_engine_set_uv_callback(&engine, test_uv_input_cb);

    uint8_t req[1024];
    uint8_t resp[1100];

    /* 1. Configure Built-in UV D-pad PIN without clientPIN */
    assert(!fido2_uv_pin_is_set(&engine.pin));
    assert(fido2_uv_pin_set(&engine.pin, store_dir, "123") == FIDO2_ERR_PIN_POLICY_VIOLATION);
    assert(fido2_uv_pin_set(&engine.pin, store_dir, "UDLR") == FIDO2_OK);
    assert(fido2_uv_pin_is_ready(&engine.pin));

    /* getInfo advertises FIDO_2_1, uv=true, credMgmt=true, authnrCfg=true, minPINLength=4 */
    req[0] = Fido2CmdGetInfo;
    size_t rlen = fido2_engine_handle_cbor(&engine, req, 1, resp, sizeof(resp));
    assert(rlen > 1 && resp[0] == FIDO2_OK);
    Fido2CborCursor cur;
    fido2_cbor_cursor_init(&cur, resp + 1, rlen - 1);
    size_t mp = 0;
    assert(fido2_cbor_read_map_start(&cur, &mp) && mp == 11);
    bool saw_fido21 = false;
    bool saw_uv_true = false;
    bool saw_cred_mgmt = false;
    bool saw_authnr_cfg = false;
    uint64_t min_pin_len = 0;
    for(size_t i = 0; i < mp; i++) {
        uint64_t k = 0;
        assert(fido2_cbor_read_uint(&cur, &k));
        if(k == 0x01) {
            size_t arr = 0;
            assert(fido2_cbor_read_array_start(&cur, &arr));
            for(size_t j = 0; j < arr; j++) {
                const uint8_t* s = NULL;
                size_t sl = 0;
                assert(fido2_cbor_read_text_ptr(&cur, &s, &sl));
                if(sl == 8 && memcmp(s, "FIDO_2_1", 8) == 0) saw_fido21 = true;
            }
        } else if(k == 0x04) {
            size_t op = 0;
            assert(fido2_cbor_read_map_start(&cur, &op));
            for(size_t j = 0; j < op; j++) {
                const uint8_t* s = NULL;
                size_t sl = 0;
                bool b = false;
                assert(fido2_cbor_read_text_ptr(&cur, &s, &sl));
                assert(fido2_cbor_read_bool(&cur, &b));
                if(sl == 2 && memcmp(s, "uv", 2) == 0 && b) saw_uv_true = true;
                if(sl == 8 && memcmp(s, "credMgmt", 8) == 0 && b) saw_cred_mgmt = true;
                if(sl == 9 && memcmp(s, "authnrCfg", 9) == 0 && b) saw_authnr_cfg = true;
            }
        } else if(k == 0x0D) {
            assert(fido2_cbor_read_uint(&cur, &min_pin_len));
        } else {
            assert(fido2_cbor_skip(&cur));
        }
    }
    assert(saw_fido21 && saw_uv_true && saw_cred_mgmt && saw_authnr_cfg && min_pin_len == 4);

    /* 2. makeCredential with uv=true via D-pad PIN (no clientPIN) */
    uint8_t cdh[32];
    memset(cdh, 0x33, sizeof(cdh));
    const uint8_t uid1[] = {0x11, 0x22};
    Fido2CborEncoder enc;
    fido2_cbor_encoder_init(&enc, req + 1, sizeof(req) - 1);
    fido2_cbor_encode_map(&enc, 5);
    fido2_cbor_encode_uint(&enc, 0x01);
    fido2_cbor_encode_bytes(&enc, cdh, 32);
    fido2_cbor_encode_uint(&enc, 0x02);
    fido2_cbor_encode_map(&enc, 1);
    fido2_cbor_encode_text(&enc, "id");
    fido2_cbor_encode_text(&enc, "site1.example");
    fido2_cbor_encode_uint(&enc, 0x03);
    fido2_cbor_encode_map(&enc, 2);
    fido2_cbor_encode_text(&enc, "id");
    fido2_cbor_encode_bytes(&enc, uid1, sizeof(uid1));
    fido2_cbor_encode_text(&enc, "name");
    fido2_cbor_encode_text(&enc, "alice");
    fido2_cbor_encode_uint(&enc, 0x04);
    fido2_cbor_encode_array(&enc, 1);
    fido2_cbor_encode_map(&enc, 2);
    fido2_cbor_encode_text(&enc, "type");
    fido2_cbor_encode_text(&enc, "public-key");
    fido2_cbor_encode_text(&enc, "alg");
    fido2_cbor_encode_int(&enc, -7);
    fido2_cbor_encode_uint(&enc, 0x07);
    fido2_cbor_encode_map(&enc, 2);
    fido2_cbor_encode_text(&enc, "rk");
    fido2_cbor_encode_bool(&enc, true);
    fido2_cbor_encode_text(&enc, "uv");
    fido2_cbor_encode_bool(&enc, true);
    req[0] = Fido2CmdMakeCredential;
    rlen = fido2_engine_handle_cbor(
        &engine, req, 1 + fido2_cbor_encoder_size(&enc), resp, sizeof(resp));
    assert(rlen > 1 && resp[0] == FIDO2_OK);
    assert(uv_ctx.calls == 1);

    /* Create a second RP passkey */
    const uint8_t uid2[] = {0x33, 0x44};
    size_t qlen = build_make_cred_req(
        req,
        sizeof(req),
        cdh,
        "site2.example",
        uid2,
        sizeof(uid2),
        "bob",
        true,
        NULL,
        0,
        NULL,
        0,
        0,
        false);
    rlen = fido2_engine_handle_cbor(&engine, req, qlen, resp, sizeof(resp));
    assert(rlen > 1 && resp[0] == FIDO2_OK);

    /* 3. getPinUvAuthTokenUsingUvWithPermissions (0x06) for CM + ACFG */
    Fido2P256KeyAgreement host_ka;
    assert(fido2_crypto_p256_generate_keypair(
        host_ka.private_key, host_ka.public_x, host_ka.public_y));

    /* First getKeyAgreement */
    fido2_cbor_encoder_init(&enc, req + 1, sizeof(req) - 1);
    fido2_cbor_encode_map(&enc, 2);
    fido2_cbor_encode_uint(&enc, 0x01);
    fido2_cbor_encode_uint(&enc, FIDO2_PIN_PROTOCOL_V2);
    fido2_cbor_encode_uint(&enc, 0x02);
    fido2_cbor_encode_uint(&enc, 0x02);
    req[0] = Fido2CmdClientPin;
    rlen = fido2_engine_handle_cbor(
        &engine, req, 1 + fido2_cbor_encoder_size(&enc), resp, sizeof(resp));
    assert(rlen > 1 && resp[0] == FIDO2_OK);
    uint8_t dev_x[32], dev_y[32];
    fido2_cbor_cursor_init(&cur, resp + 1, rlen - 1);
    assert(fido2_cbor_read_map_start(&cur, &mp) && mp == 1);
    uint64_t ka_key = 0;
    assert(fido2_cbor_read_uint(&cur, &ka_key) && ka_key == 0x01);
    size_t cp = 0;
    assert(fido2_cbor_read_map_start(&cur, &cp));
    for(size_t i = 0; i < cp; i++) {
        int64_t ck = 0;
        assert(fido2_cbor_read_int(&cur, &ck));
        if(ck == -2) {
            const uint8_t* p = NULL;
            size_t n = 0;
            assert(fido2_cbor_read_bytes_ptr(&cur, &p, &n) && n == 32);
            memcpy(dev_x, p, 32);
        } else if(ck == -3) {
            const uint8_t* p = NULL;
            size_t n = 0;
            assert(fido2_cbor_read_bytes_ptr(&cur, &p, &n) && n == 32);
            memcpy(dev_y, p, 32);
        } else {
            assert(fido2_cbor_skip(&cur));
        }
    }

    uint8_t raw_z[32];
    assert(fido2_crypto_p256_ecdh_raw(&host_ka, dev_x, dev_y, raw_z));
    uint8_t aes_key[32];
    static const char aes_info[] = "CTAP2 AES key";
    assert(fido2_crypto_hkdf_sha256(
        NULL, 0, raw_z, 32, (const uint8_t*)aes_info, sizeof(aes_info) - 1, aes_key));

    /* Call subcommand 0x06 (getPinUvAuthTokenUsingUvWithPermissions) */
    fido2_cbor_encoder_init(&enc, req + 1, sizeof(req) - 1);
    fido2_cbor_encode_map(&enc, 4);
    fido2_cbor_encode_uint(&enc, 0x01);
    fido2_cbor_encode_uint(&enc, FIDO2_PIN_PROTOCOL_V2);
    fido2_cbor_encode_uint(&enc, 0x02);
    fido2_cbor_encode_uint(&enc, 0x06);
    fido2_cbor_encode_uint(&enc, 0x03);
    fido2_cbor_encode_p256_cose_key(&enc, -25, host_ka.public_x, 32, host_ka.public_y, 32);
    fido2_cbor_encode_uint(&enc, 0x09);
    fido2_cbor_encode_uint(&enc, FIDO2_PIN_PERM_CM | FIDO2_PIN_PERM_ACFG);
    req[0] = Fido2CmdClientPin;
    rlen = fido2_engine_handle_cbor(
        &engine, req, 1 + fido2_cbor_encoder_size(&enc), resp, sizeof(resp));
    assert(rlen > 1 && resp[0] == FIDO2_OK);
    fido2_cbor_cursor_init(&cur, resp + 1, rlen - 1);
    assert(fido2_cbor_read_map_start(&cur, &mp) && mp == 1);
    uint64_t tk = 0;
    const uint8_t* enc_tok = NULL;
    size_t enc_tok_len = 0;
    assert(fido2_cbor_read_uint(&cur, &tk) && tk == 0x02);
    assert(fido2_cbor_read_bytes_ptr(&cur, &enc_tok, &enc_tok_len));
    uint8_t pin_token[32];
    size_t pt_len = 0;
    assert(
        fido2_pin_decrypt_with_protocol(
            FIDO2_PIN_PROTOCOL_V2,
            aes_key,
            enc_tok,
            enc_tok_len,
            pin_token,
            sizeof(pin_token),
            &pt_len) &&
        pt_len == 32);

    /* 4. credentialManagement: getCredsMetadata (0x01) */
    uint8_t cm_msg[128];
    cm_msg[0] = 0x01;
    uint8_t mac[32];
    assert(fido2_crypto_hmac_sha256(pin_token, 32, cm_msg, 1, mac));
    fido2_cbor_encoder_init(&enc, req + 1, sizeof(req) - 1);
    fido2_cbor_encode_map(&enc, 3);
    fido2_cbor_encode_uint(&enc, 0x01);
    fido2_cbor_encode_uint(&enc, 0x01);
    fido2_cbor_encode_uint(&enc, 0x03);
    fido2_cbor_encode_uint(&enc, FIDO2_PIN_PROTOCOL_V2);
    fido2_cbor_encode_uint(&enc, 0x04);
    fido2_cbor_encode_bytes(&enc, mac, 32);
    req[0] = Fido2CmdCredMgmt;
    rlen = fido2_engine_handle_cbor(
        &engine, req, 1 + fido2_cbor_encoder_size(&enc), resp, sizeof(resp));
    assert(rlen > 1 && resp[0] == FIDO2_OK);
    fido2_cbor_cursor_init(&cur, resp + 1, rlen - 1);
    assert(fido2_cbor_read_map_start(&cur, &mp) && mp == 2);
    uint64_t rk_cnt = 0, rem_cnt = 0, rk_k = 0;
    assert(
        fido2_cbor_read_uint(&cur, &rk_k) && rk_k == 0x01 && fido2_cbor_read_uint(&cur, &rk_cnt) &&
        rk_cnt == 2);
    assert(
        fido2_cbor_read_uint(&cur, &rk_k) && rk_k == 0x02 &&
        fido2_cbor_read_uint(&cur, &rem_cnt) && rem_cnt == FIDO2_MAX_CREDENTIALS - 2);

    /* enumerateRPsBegin (0x02) + enumerateRPsGetNextRP (0x03) */
    cm_msg[0] = 0x02;
    assert(fido2_crypto_hmac_sha256(pin_token, 32, cm_msg, 1, mac));
    fido2_cbor_encoder_init(&enc, req + 1, sizeof(req) - 1);
    fido2_cbor_encode_map(&enc, 3);
    fido2_cbor_encode_uint(&enc, 0x01);
    fido2_cbor_encode_uint(&enc, 0x02);
    fido2_cbor_encode_uint(&enc, 0x03);
    fido2_cbor_encode_uint(&enc, FIDO2_PIN_PROTOCOL_V2);
    fido2_cbor_encode_uint(&enc, 0x04);
    fido2_cbor_encode_bytes(&enc, mac, 32);
    req[0] = Fido2CmdCredMgmt;
    rlen = fido2_engine_handle_cbor(
        &engine, req, 1 + fido2_cbor_encoder_size(&enc), resp, sizeof(resp));
    assert(rlen > 1 && resp[0] == FIDO2_OK);

    fido2_cbor_encoder_init(&enc, req + 1, sizeof(req) - 1);
    fido2_cbor_encode_map(&enc, 1);
    fido2_cbor_encode_uint(&enc, 0x01);
    fido2_cbor_encode_uint(&enc, 0x03);
    req[0] = Fido2CmdCredMgmt;
    rlen = fido2_engine_handle_cbor(
        &engine, req, 1 + fido2_cbor_encoder_size(&enc), resp, sizeof(resp));
    assert(rlen > 1 && resp[0] == FIDO2_OK);

    /* enumerateCredentialsBegin (0x04) for site1.example */
    uint8_t rp1_hash[32];
    fido2_crypto_sha256((const uint8_t*)"site1.example", 13, rp1_hash);
    uint8_t params_buf[256];
    Fido2CborEncoder penc;
    fido2_cbor_encoder_init(&penc, params_buf, sizeof(params_buf));
    fido2_cbor_encode_map(&penc, 1);
    fido2_cbor_encode_uint(&penc, 0x01);
    fido2_cbor_encode_bytes(&penc, rp1_hash, 32);
    size_t plen = fido2_cbor_encoder_size(&penc);
    cm_msg[0] = 0x04;
    memcpy(cm_msg + 1, params_buf, plen);
    assert(fido2_crypto_hmac_sha256(pin_token, 32, cm_msg, 1 + plen, mac));
    fido2_cbor_encoder_init(&enc, req + 1, sizeof(req) - 1);
    fido2_cbor_encode_map(&enc, 4);
    fido2_cbor_encode_uint(&enc, 0x01);
    fido2_cbor_encode_uint(&enc, 0x04);
    fido2_cbor_encode_uint(&enc, 0x02);
    fido2_cbor_encode_map(&enc, 1);
    fido2_cbor_encode_uint(&enc, 0x01);
    fido2_cbor_encode_bytes(&enc, rp1_hash, 32);
    fido2_cbor_encode_uint(&enc, 0x03);
    fido2_cbor_encode_uint(&enc, FIDO2_PIN_PROTOCOL_V2);
    fido2_cbor_encode_uint(&enc, 0x04);
    fido2_cbor_encode_bytes(&enc, mac, 32);
    req[0] = Fido2CmdCredMgmt;
    rlen = fido2_engine_handle_cbor(
        &engine, req, 1 + fido2_cbor_encoder_size(&enc), resp, sizeof(resp));
    assert(rlen > 1 && resp[0] == FIDO2_OK);
    uint8_t cred1_id[FIDO2_CREDENTIAL_ID_LEN];
    fido2_cbor_cursor_init(&cur, resp + 1, rlen - 1);
    assert(fido2_cbor_read_map_start(&cur, &mp) && mp == 5);
    bool got_cred1 = false;
    for(size_t i = 0; i < mp; i++) {
        uint64_t k = 0;
        assert(fido2_cbor_read_uint(&cur, &k));
        if(k == 0x07) {
            size_t dp = 0;
            assert(fido2_cbor_read_map_start(&cur, &dp));
            for(size_t j = 0; j < dp; j++) {
                const uint8_t* dk = NULL;
                size_t dkl = 0;
                assert(fido2_cbor_read_text_ptr(&cur, &dk, &dkl));
                if(dkl == 2 && memcmp(dk, "id", 2) == 0) {
                    const uint8_t* idp = NULL;
                    size_t idl = 0;
                    assert(
                        fido2_cbor_read_bytes_ptr(&cur, &idp, &idl) &&
                        idl == FIDO2_CREDENTIAL_ID_LEN);
                    memcpy(cred1_id, idp, idl);
                    got_cred1 = true;
                } else {
                    assert(fido2_cbor_skip(&cur));
                }
            }
        } else {
            assert(fido2_cbor_skip(&cur));
        }
    }
    assert(got_cred1);

    /* updateUserInformation (0x07) */
    fido2_cbor_encoder_init(&penc, params_buf, sizeof(params_buf));
    fido2_cbor_encode_map(&penc, 2);
    fido2_cbor_encode_uint(&penc, 0x02);
    fido2_cbor_encode_map(&penc, 2);
    fido2_cbor_encode_text(&penc, "id");
    fido2_cbor_encode_bytes(&penc, cred1_id, sizeof(cred1_id));
    fido2_cbor_encode_text(&penc, "type");
    fido2_cbor_encode_text(&penc, "public-key");
    fido2_cbor_encode_uint(&penc, 0x03);
    fido2_cbor_encode_map(&penc, 2);
    fido2_cbor_encode_text(&penc, "id");
    fido2_cbor_encode_bytes(&penc, uid1, sizeof(uid1));
    fido2_cbor_encode_text(&penc, "name");
    fido2_cbor_encode_text(&penc, "alice_renamed");
    plen = fido2_cbor_encoder_size(&penc);
    cm_msg[0] = 0x07;
    memcpy(cm_msg + 1, params_buf, plen);
    assert(fido2_crypto_hmac_sha256(pin_token, 32, cm_msg, 1 + plen, mac));
    fido2_cbor_encoder_init(&enc, req + 1, sizeof(req) - 1);
    fido2_cbor_encode_map(&enc, 4);
    fido2_cbor_encode_uint(&enc, 0x01);
    fido2_cbor_encode_uint(&enc, 0x07);
    fido2_cbor_encode_uint(&enc, 0x02);
    fido2_cbor_encode_map(&enc, 2);
    fido2_cbor_encode_uint(&enc, 0x02);
    fido2_cbor_encode_map(&enc, 2);
    fido2_cbor_encode_text(&enc, "id");
    fido2_cbor_encode_bytes(&enc, cred1_id, sizeof(cred1_id));
    fido2_cbor_encode_text(&enc, "type");
    fido2_cbor_encode_text(&enc, "public-key");
    fido2_cbor_encode_uint(&enc, 0x03);
    fido2_cbor_encode_map(&enc, 2);
    fido2_cbor_encode_text(&enc, "id");
    fido2_cbor_encode_bytes(&enc, uid1, sizeof(uid1));
    fido2_cbor_encode_text(&enc, "name");
    fido2_cbor_encode_text(&enc, "alice_renamed");
    fido2_cbor_encode_uint(&enc, 0x03);
    fido2_cbor_encode_uint(&enc, FIDO2_PIN_PROTOCOL_V2);
    fido2_cbor_encode_uint(&enc, 0x04);
    fido2_cbor_encode_bytes(&enc, mac, 32);
    req[0] = Fido2CmdCredMgmt;
    rlen = fido2_engine_handle_cbor(
        &engine, req, 1 + fido2_cbor_encoder_size(&enc), resp, sizeof(resp));
    assert(rlen == 1 && resp[0] == FIDO2_OK);
    assert(strcmp(engine.store.entries[0].user_name, "alice_renamed") == 0);

    /* deleteCredential (0x06) */
    fido2_cbor_encoder_init(&penc, params_buf, sizeof(params_buf));
    fido2_cbor_encode_map(&penc, 1);
    fido2_cbor_encode_uint(&penc, 0x02);
    fido2_cbor_encode_map(&penc, 2);
    fido2_cbor_encode_text(&penc, "id");
    fido2_cbor_encode_bytes(&penc, cred1_id, sizeof(cred1_id));
    fido2_cbor_encode_text(&penc, "type");
    fido2_cbor_encode_text(&penc, "public-key");
    plen = fido2_cbor_encoder_size(&penc);
    cm_msg[0] = 0x06;
    memcpy(cm_msg + 1, params_buf, plen);
    assert(fido2_crypto_hmac_sha256(pin_token, 32, cm_msg, 1 + plen, mac));
    fido2_cbor_encoder_init(&enc, req + 1, sizeof(req) - 1);
    fido2_cbor_encode_map(&enc, 4);
    fido2_cbor_encode_uint(&enc, 0x01);
    fido2_cbor_encode_uint(&enc, 0x06);
    fido2_cbor_encode_uint(&enc, 0x02);
    fido2_cbor_encode_map(&enc, 1);
    fido2_cbor_encode_uint(&enc, 0x02);
    fido2_cbor_encode_map(&enc, 2);
    fido2_cbor_encode_text(&enc, "id");
    fido2_cbor_encode_bytes(&enc, cred1_id, sizeof(cred1_id));
    fido2_cbor_encode_text(&enc, "type");
    fido2_cbor_encode_text(&enc, "public-key");
    fido2_cbor_encode_uint(&enc, 0x03);
    fido2_cbor_encode_uint(&enc, FIDO2_PIN_PROTOCOL_V2);
    fido2_cbor_encode_uint(&enc, 0x04);
    fido2_cbor_encode_bytes(&enc, mac, 32);
    req[0] = Fido2CmdCredMgmt;
    rlen = fido2_engine_handle_cbor(
        &engine, req, 1 + fido2_cbor_encoder_size(&enc), resp, sizeof(resp));
    assert(rlen == 1 && resp[0] == FIDO2_OK);
    assert(engine.store.count == 1);

    /* 5. authenticatorConfig (0x0D): toggleAlwaysUv (0x02) and setMinPINLength (0x03) */
    uint8_t acfg_msg[128];
    memset(acfg_msg, 0xFF, 32);
    acfg_msg[32] = Fido2CmdConfig;
    acfg_msg[33] = 0x02;
    assert(fido2_crypto_hmac_sha256(pin_token, 32, acfg_msg, 34, mac));
    fido2_cbor_encoder_init(&enc, req + 1, sizeof(req) - 1);
    fido2_cbor_encode_map(&enc, 3);
    fido2_cbor_encode_uint(&enc, 0x01);
    fido2_cbor_encode_uint(&enc, 0x02);
    fido2_cbor_encode_uint(&enc, 0x03);
    fido2_cbor_encode_uint(&enc, FIDO2_PIN_PROTOCOL_V2);
    fido2_cbor_encode_uint(&enc, 0x04);
    fido2_cbor_encode_bytes(&enc, mac, 32);
    req[0] = Fido2CmdConfig;
    rlen = fido2_engine_handle_cbor(
        &engine, req, 1 + fido2_cbor_encoder_size(&enc), resp, sizeof(resp));
    assert(rlen == 1 && resp[0] == FIDO2_OK);
    assert(fido2_engine_get_always_uv(&engine));

    /* setMinPINLength = 6 */
    fido2_cbor_encoder_init(&penc, params_buf, sizeof(params_buf));
    fido2_cbor_encode_map(&penc, 1);
    fido2_cbor_encode_uint(&penc, 0x01);
    fido2_cbor_encode_uint(&penc, 6);
    plen = fido2_cbor_encoder_size(&penc);
    acfg_msg[33] = 0x03;
    memcpy(acfg_msg + 34, params_buf, plen);
    assert(fido2_crypto_hmac_sha256(pin_token, 32, acfg_msg, 34 + plen, mac));
    fido2_cbor_encoder_init(&enc, req + 1, sizeof(req) - 1);
    fido2_cbor_encode_map(&enc, 4);
    fido2_cbor_encode_uint(&enc, 0x01);
    fido2_cbor_encode_uint(&enc, 0x03);
    fido2_cbor_encode_uint(&enc, 0x02);
    fido2_cbor_encode_map(&enc, 1);
    fido2_cbor_encode_uint(&enc, 0x01);
    fido2_cbor_encode_uint(&enc, 6);
    fido2_cbor_encode_uint(&enc, 0x03);
    fido2_cbor_encode_uint(&enc, FIDO2_PIN_PROTOCOL_V2);
    fido2_cbor_encode_uint(&enc, 0x04);
    fido2_cbor_encode_bytes(&enc, mac, 32);
    req[0] = Fido2CmdConfig;
    rlen = fido2_engine_handle_cbor(
        &engine, req, 1 + fido2_cbor_encoder_size(&enc), resp, sizeof(resp));
    assert(rlen == 1 && resp[0] == FIDO2_OK);
    assert(fido2_engine_get_min_pin_length(&engine) == 6);
    assert(
        fido2_pin_set_plaintext(&engine.pin, store_dir, "12345") ==
        FIDO2_ERR_PIN_POLICY_VIOLATION);
    assert(fido2_pin_set_plaintext(&engine.pin, store_dir, "123456") == FIDO2_OK);

    /* 6. Built-in UV separate lockout counter & fallback to clientPIN */
    for(unsigned i = 0; i < FIDO2_UV_PIN_RETRIES_MAX; i++) {
        uint8_t st_uv = fido2_uv_pin_verify(&engine.pin, store_dir, "UUUU");
        if(i == FIDO2_UV_PIN_RETRIES_MAX - 1) {
            assert(st_uv == FIDO2_ERR_UV_BLOCKED);
        } else {
            assert(st_uv == FIDO2_ERR_UV_INVALID);
        }
    }
    assert(fido2_uv_pin_get_retries(&engine.pin) == 0);
    assert(!fido2_uv_pin_is_ready(&engine.pin));
    /* clientPIN retries are completely separate and still 8! */
    assert(fido2_pin_get_retries(&engine.pin) == FIDO2_PIN_RETRIES_MAX);

    /* Reload from /int state: UV lockout persists, minPinLength=6 persists */
    fido2_engine_deinit(&engine);
    assert(fido2_engine_init(
        &engine,
        store_dir,
        test_approval_cb,
        test_counter_next_cb,
        test_legacy_derive_cb,
        NULL,
        test_now_ms_cb,
        &ctx));
    assert(fido2_uv_pin_get_retries(&engine.pin) == 0);
    assert(fido2_engine_get_min_pin_length(&engine) == 6);

    /* makeCredential with uv=true falls back to FIDO2_ERR_PIN_REQUIRED since clientPIN is set */
    qlen = build_make_cred_req(
        req,
        sizeof(req),
        cdh,
        "site3.example",
        uid1,
        sizeof(uid1),
        "carol",
        true,
        NULL,
        0,
        NULL,
        0,
        0,
        false);
    rlen = fido2_engine_handle_cbor(&engine, req, qlen, resp, sizeof(resp));
    assert(rlen == 1 && resp[0] == FIDO2_ERR_PIN_REQUIRED);

    fido2_engine_deinit(&engine);
    passkey_store_set_host_test_env(NULL, NULL, NULL, NULL);
}

static int count_pk_files(const char* dir_path) {
    DIR* d = opendir(dir_path);
    assert(d != NULL);
    struct dirent* ent;
    int pk_count = 0;
    while((ent = readdir(d)) != NULL) {
        size_t nl = strlen(ent->d_name);
        if(nl > 3 && strcmp(ent->d_name + nl - 3, ".pk") == 0) pk_count++;
    }
    closedir(d);
    return pk_count;
}

static void test_resident_overwrite_deferred(void) {
    char tmp_dir[] = "/tmp/u2f_rk_defer_XXXXXX";
    assert(mkdtemp(tmp_dir) != NULL);

    char state_path[256];
    snprintf(state_path, sizeof(state_path), "%s/int.state", tmp_dir);
    char store_dir[256];
    snprintf(store_dir, sizeof(store_dir), "%s/store", tmp_dir);
    assert(mkdir(store_dir, 0700) == 0);
    passkey_store_set_host_test_env(state_path, NULL, NULL, NULL);

    TestCtx ctx = {.counter = 0, .now_ms = 1000, .next_approval = Fido2ApprovalApproved};
    memset(ctx.legacy_device_key, 0x42, sizeof(ctx.legacy_device_key));

    Fido2Engine engine;
    assert(fido2_engine_init(
        &engine,
        store_dir,
        test_approval_cb,
        test_counter_next_cb,
        test_legacy_derive_cb,
        NULL,
        test_now_ms_cb,
        &ctx));

    uint8_t req[1024];
    uint8_t resp[1100];
    uint8_t cdh[32];
    memset(cdh, 0xBB, sizeof(cdh));
    const uint8_t uid[] = {0x01, 0x02, 0x03, 0x04};

    /* 1. Seed 1 resident passkey for ("example.com", {0x01,0x02,0x03,0x04}) */
    size_t qlen = build_make_cred_req(
        req,
        sizeof(req),
        cdh,
        "example.com",
        uid,
        sizeof(uid),
        "alice@example.com",
        true,
        NULL,
        0,
        NULL,
        0,
        0,
        false);
    size_t rlen = fido2_engine_handle_cbor(&engine, req, qlen, resp, sizeof(resp));
    assert(rlen > 1 && resp[0] == FIDO2_OK);
    assert(engine.store.count == 1);
    assert(count_pk_files(store_dir) == 1);

    uint8_t orig_cred_id[FIDO2_CREDENTIAL_ID_LEN];
    memcpy(orig_cred_id, engine.store.entries[0].credential_id, FIDO2_CREDENTIAL_ID_LEN);

    /* 2. Denied / timed-out / canceled makeCredential must NOT delete existing resident key */
    const struct {
        Fido2ApprovalResult approval;
        uint8_t expected_status;
    } cases[] = {
        {Fido2ApprovalDenied, FIDO2_ERR_OPERATION_DENIED},
        {Fido2ApprovalTimeout, FIDO2_ERR_USER_ACTION_TIMEOUT},
        {Fido2ApprovalCanceled, FIDO2_ERR_KEEPALIVE_CANCEL},
    };
    for(size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        ctx.next_approval = cases[i].approval;
        rlen = fido2_engine_handle_cbor(&engine, req, qlen, resp, sizeof(resp));
        assert(rlen == 1 && resp[0] == cases[i].expected_status);
        assert(engine.store.count == 1);
        assert(count_pk_files(store_dir) == 1);
        assert(
            memcmp(engine.store.entries[0].credential_id, orig_cred_id, FIDO2_CREDENTIAL_ID_LEN) ==
            0);
    }

    /* Reload from disk to confirm the original credential is still persisted */
    Fido2CredentialStore reloaded;
    assert(passkey_store_init(&reloaded, store_dir));
    assert(reloaded.count == 1);
    assert(memcmp(reloaded.entries[0].credential_id, orig_cred_id, FIDO2_CREDENTIAL_ID_LEN) == 0);

    /* 3. Approved makeCredential replaces the existing resident credential */
    ctx.next_approval = Fido2ApprovalApproved;
    rlen = fido2_engine_handle_cbor(&engine, req, qlen, resp, sizeof(resp));
    assert(rlen > 1 && resp[0] == FIDO2_OK);
    assert(engine.store.count == 1);
    assert(count_pk_files(store_dir) == 1);
    assert(
        memcmp(engine.store.entries[0].credential_id, orig_cred_id, FIDO2_CREDENTIAL_ID_LEN) != 0);

    uint8_t replaced_cred_id[FIDO2_CREDENTIAL_ID_LEN];
    memcpy(replaced_cred_id, engine.store.entries[0].credential_id, FIDO2_CREDENTIAL_ID_LEN);

    /* 4. Fill store to FIDO2_MAX_CREDENTIALS and verify full-store overwrite behavior */
    for(size_t i = 1; i < FIDO2_MAX_CREDENTIALS; i++) {
        uint8_t fill_uid[4] = {0x10, 0x20, (uint8_t)(i >> 8), (uint8_t)i};
        char uname[32];
        snprintf(uname, sizeof(uname), "user%zu@example.com", i);
        size_t flen = build_make_cred_req(
            req,
            sizeof(req),
            cdh,
            "example.com",
            fill_uid,
            sizeof(fill_uid),
            uname,
            true,
            NULL,
            0,
            NULL,
            0,
            0,
            false);
        rlen = fido2_engine_handle_cbor(&engine, req, flen, resp, sizeof(resp));
        assert(rlen > 1 && resp[0] == FIDO2_OK);
    }
    assert(engine.store.count == FIDO2_MAX_CREDENTIALS);
    assert(count_pk_files(store_dir) == (int)FIDO2_MAX_CREDENTIALS);

    /* New user at full capacity -> KEY_STORE_FULL */
    const uint8_t new_uid[] = {0x99, 0x99, 0x99, 0x99};
    size_t nlen = build_make_cred_req(
        req,
        sizeof(req),
        cdh,
        "example.com",
        new_uid,
        sizeof(new_uid),
        "new@example.com",
        true,
        NULL,
        0,
        NULL,
        0,
        0,
        false);
    rlen = fido2_engine_handle_cbor(&engine, req, nlen, resp, sizeof(resp));
    assert(rlen == 1 && resp[0] == FIDO2_ERR_KEY_STORE_FULL);
    assert(engine.store.count == FIDO2_MAX_CREDENTIALS);
    assert(count_pk_files(store_dir) == (int)FIDO2_MAX_CREDENTIALS);

    /* Non-resident key for existing user at full capacity -> KEY_STORE_FULL */
    size_t nrk_len = build_make_cred_req(
        req,
        sizeof(req),
        cdh,
        "example.com",
        uid,
        sizeof(uid),
        "alice@example.com",
        false,
        NULL,
        0,
        NULL,
        0,
        0,
        false);
    rlen = fido2_engine_handle_cbor(&engine, req, nrk_len, resp, sizeof(resp));
    assert(rlen == 1 && resp[0] == FIDO2_ERR_KEY_STORE_FULL);
    assert(engine.store.count == FIDO2_MAX_CREDENTIALS);
    assert(count_pk_files(store_dir) == (int)FIDO2_MAX_CREDENTIALS);

    /* Denied overwrite of existing resident key at full capacity -> intact */
    qlen = build_make_cred_req(
        req,
        sizeof(req),
        cdh,
        "example.com",
        uid,
        sizeof(uid),
        "alice@example.com",
        true,
        NULL,
        0,
        NULL,
        0,
        0,
        false);
    ctx.next_approval = Fido2ApprovalDenied;
    rlen = fido2_engine_handle_cbor(&engine, req, qlen, resp, sizeof(resp));
    assert(rlen == 1 && resp[0] == FIDO2_ERR_OPERATION_DENIED);
    assert(engine.store.count == FIDO2_MAX_CREDENTIALS);
    assert(count_pk_files(store_dir) == (int)FIDO2_MAX_CREDENTIALS);
    size_t found_idx = 0;
    assert(passkey_store_find_by_id(
        &engine.store, replaced_cred_id, FIDO2_CREDENTIAL_ID_LEN, &found_idx));

    /* Approved overwrite of existing resident key at full capacity -> succeeds */
    ctx.next_approval = Fido2ApprovalApproved;
    rlen = fido2_engine_handle_cbor(&engine, req, qlen, resp, sizeof(resp));
    assert(rlen > 1 && resp[0] == FIDO2_OK);
    assert(engine.store.count == FIDO2_MAX_CREDENTIALS);
    assert(count_pk_files(store_dir) == (int)FIDO2_MAX_CREDENTIALS);
    assert(!passkey_store_find_by_id(
        &engine.store, replaced_cred_id, FIDO2_CREDENTIAL_ID_LEN, &found_idx));

    fido2_engine_deinit(&engine);
    passkey_store_set_host_test_env(NULL, NULL, NULL, NULL);
}

static void test_config_requires_auth(void) {
    char tmp_dir[] = "/tmp/u2f_cfg_auth_XXXXXX";
    assert(mkdtemp(tmp_dir) != NULL);

    char state_path[256];
    snprintf(state_path, sizeof(state_path), "%s/int.state", tmp_dir);
    char store_dir[256];
    snprintf(store_dir, sizeof(store_dir), "%s/store", tmp_dir);
    assert(mkdir(store_dir, 0700) == 0);

    passkey_store_set_host_test_env(state_path, NULL, NULL, NULL);

    TestCtx ctx = {
        .counter = 0,
        .now_ms = 5000,
        .next_approval = Fido2ApprovalApproved,
        .uv_ctx = NULL,
    };

    Fido2Engine engine;
    assert(fido2_engine_init(
        &engine,
        store_dir,
        test_approval_cb,
        test_counter_next_cb,
        test_legacy_derive_cb,
        NULL,
        test_now_ms_cb,
        &ctx));

    assert(!fido2_pin_is_set(&engine.pin));
    assert(!fido2_uv_pin_is_set(&engine.pin));
    assert(fido2_engine_get_min_pin_length(&engine) == FIDO2_MIN_PIN_LENGTH);
    assert(!fido2_engine_get_always_uv(&engine));

    uint8_t req[256];
    uint8_t resp[256];
    Fido2CborEncoder enc;
    size_t rlen = 0;

    /* 1. Unauthenticated setMinPINLength (0x03) = 63 on fresh engine -> PIN_NOT_SET */
    fido2_cbor_encoder_init(&enc, req + 1, sizeof(req) - 1);
    fido2_cbor_encode_map(&enc, 2);
    fido2_cbor_encode_uint(&enc, 0x01);
    fido2_cbor_encode_uint(&enc, 0x03);
    fido2_cbor_encode_uint(&enc, 0x02);
    fido2_cbor_encode_map(&enc, 1);
    fido2_cbor_encode_uint(&enc, 0x01);
    fido2_cbor_encode_uint(&enc, 63);
    req[0] = Fido2CmdConfig;
    rlen = fido2_engine_handle_cbor(
        &engine, req, 1U + fido2_cbor_encoder_size(&enc), resp, sizeof(resp));
    assert(rlen == 1 && resp[0] == FIDO2_ERR_PIN_NOT_SET);
    assert(fido2_engine_get_min_pin_length(&engine) == FIDO2_MIN_PIN_LENGTH);
    assert(!fido2_engine_get_always_uv(&engine));

    /* 2. Unauthenticated toggleAlwaysUv (0x02) on fresh engine -> PIN_NOT_SET */
    fido2_cbor_encoder_init(&enc, req + 1, sizeof(req) - 1);
    fido2_cbor_encode_map(&enc, 1);
    fido2_cbor_encode_uint(&enc, 0x01);
    fido2_cbor_encode_uint(&enc, 0x02);
    req[0] = Fido2CmdConfig;
    rlen = fido2_engine_handle_cbor(
        &engine, req, 1U + fido2_cbor_encoder_size(&enc), resp, sizeof(resp));
    assert(rlen == 1 && resp[0] == FIDO2_ERR_PIN_NOT_SET);
    assert(fido2_engine_get_min_pin_length(&engine) == FIDO2_MIN_PIN_LENGTH);
    assert(!fido2_engine_get_always_uv(&engine));

    /* 3. Sending pinUvAuthParam when no PIN or UV PIN is set -> PIN_NOT_SET */
    uint8_t dummy_auth[32];
    memset(dummy_auth, 0xAA, sizeof(dummy_auth));
    fido2_cbor_encoder_init(&enc, req + 1, sizeof(req) - 1);
    fido2_cbor_encode_map(&enc, 3);
    fido2_cbor_encode_uint(&enc, 0x01);
    fido2_cbor_encode_uint(&enc, 0x02);
    fido2_cbor_encode_uint(&enc, 0x03);
    fido2_cbor_encode_uint(&enc, FIDO2_PIN_PROTOCOL_V2);
    fido2_cbor_encode_uint(&enc, 0x04);
    fido2_cbor_encode_bytes(&enc, dummy_auth, sizeof(dummy_auth));
    req[0] = Fido2CmdConfig;
    rlen = fido2_engine_handle_cbor(
        &engine, req, 1U + fido2_cbor_encoder_size(&enc), resp, sizeof(resp));
    assert(rlen == 1 && resp[0] == FIDO2_ERR_PIN_NOT_SET);
    assert(!fido2_engine_get_always_uv(&engine));

    /* 4. Missing subCommand -> MISSING_PARAMETER */
    fido2_cbor_encoder_init(&enc, req + 1, sizeof(req) - 1);
    fido2_cbor_encode_map(&enc, 0);
    req[0] = Fido2CmdConfig;
    rlen = fido2_engine_handle_cbor(
        &engine, req, 1U + fido2_cbor_encoder_size(&enc), resp, sizeof(resp));
    assert(rlen == 1 && resp[0] == FIDO2_ERR_MISSING_PARAMETER);
    assert(fido2_engine_get_min_pin_length(&engine) == FIDO2_MIN_PIN_LENGTH);
    assert(!fido2_engine_get_always_uv(&engine));

    /* 5. Unsupported subCommand (0x01) on fresh engine -> PIN_NOT_SET */
    fido2_cbor_encoder_init(&enc, req + 1, sizeof(req) - 1);
    fido2_cbor_encode_map(&enc, 1);
    fido2_cbor_encode_uint(&enc, 0x01);
    fido2_cbor_encode_uint(&enc, 0x01);
    req[0] = Fido2CmdConfig;
    rlen = fido2_engine_handle_cbor(
        &engine, req, 1U + fido2_cbor_encoder_size(&enc), resp, sizeof(resp));
    assert(rlen == 1 && resp[0] == FIDO2_ERR_PIN_NOT_SET);

    /* 6. Once a PIN is set, unauthenticated request -> PIN_REQUIRED */
    assert(fido2_pin_set_plaintext(&engine.pin, store_dir, "1234") == FIDO2_OK);
    fido2_cbor_encoder_init(&enc, req + 1, sizeof(req) - 1);
    fido2_cbor_encode_map(&enc, 1);
    fido2_cbor_encode_uint(&enc, 0x01);
    fido2_cbor_encode_uint(&enc, 0x02);
    req[0] = Fido2CmdConfig;
    rlen = fido2_engine_handle_cbor(
        &engine, req, 1U + fido2_cbor_encoder_size(&enc), resp, sizeof(resp));
    assert(rlen == 1 && resp[0] == FIDO2_ERR_PIN_REQUIRED);
    assert(fido2_engine_get_min_pin_length(&engine) == FIDO2_MIN_PIN_LENGTH);
    assert(!fido2_engine_get_always_uv(&engine));

    fido2_engine_deinit(&engine);
    passkey_store_set_host_test_env(NULL, NULL, NULL, NULL);
}

static void test_pin_anti_rollback(void) {
    char tmp_dir[] = "/tmp/u2f_pin_rb_XXXXXX";
    assert(mkdtemp(tmp_dir) != NULL);

    char state_path[256];
    snprintf(state_path, sizeof(state_path), "%s/int.state", tmp_dir);
    char store_dir[256];
    snprintf(store_dir, sizeof(store_dir), "%s/store", tmp_dir);
    assert(mkdir(store_dir, 0700) == 0);
    char pin_path[300];
    snprintf(pin_path, sizeof(pin_path), "%s/pin.dat", store_dir);
    char uv_pin_path[300];
    snprintf(uv_pin_path, sizeof(uv_pin_path), "%s/uv_pin.dat", store_dir);

    HardeningHostCtx hctx = {0};
    passkey_store_set_host_test_env(state_path, hardening_rtc_get, hardening_rtc_set, &hctx);

    TestCtx ctx = {.counter = 0, .now_ms = 1000, .next_approval = Fido2ApprovalApproved};

    /* Build reusable CTAP2 requests: toggleAlwaysUv, clientPin(setPin), getAssertion */
    uint8_t toggle_req[64];
    Fido2CborEncoder enc;
    assert(fido2_cbor_encoder_init(&enc, toggle_req + 1, sizeof(toggle_req) - 1));
    toggle_req[0] = Fido2CmdConfig;
    assert(fido2_cbor_encode_map(&enc, 1));
    assert(fido2_cbor_encode_uint(&enc, 0x01) && fido2_cbor_encode_uint(&enc, 0x02));
    size_t toggle_len = 1 + fido2_cbor_encoder_size(&enc);

    uint8_t setpin_req[64];
    assert(fido2_cbor_encoder_init(&enc, setpin_req + 1, sizeof(setpin_req) - 1));
    setpin_req[0] = Fido2CmdClientPin;
    assert(fido2_cbor_encode_map(&enc, 2));
    assert(
        fido2_cbor_encode_uint(&enc, 0x01) && fido2_cbor_encode_uint(&enc, FIDO2_PIN_PROTOCOL_V2));
    assert(fido2_cbor_encode_uint(&enc, 0x02) && fido2_cbor_encode_uint(&enc, 0x03));
    size_t setpin_len = 1 + fido2_cbor_encoder_size(&enc);

    uint8_t cdh[32];
    memset(cdh, 0x5A, sizeof(cdh));
    uint8_t ga_req[128];
    assert(fido2_cbor_encoder_init(&enc, ga_req + 1, sizeof(ga_req) - 1));
    ga_req[0] = Fido2CmdGetAssertion;
    assert(fido2_cbor_encode_map(&enc, 2));
    assert(fido2_cbor_encode_uint(&enc, 0x01) && fido2_cbor_encode_text(&enc, "rollback.example"));
    assert(fido2_cbor_encode_uint(&enc, 0x02) && fido2_cbor_encode_bytes(&enc, cdh, sizeof(cdh)));
    size_t ga_len = 1 + fido2_cbor_encoder_size(&enc);

    uint8_t resp[256];
    size_t rlen = 0;

    /* 1. End-to-end: configure PIN + UV PIN + alwaysUv + credential, then delete both PIN files */
    Fido2Engine engine;
    assert(fido2_engine_init(
        &engine,
        store_dir,
        test_approval_cb,
        test_counter_next_cb,
        test_legacy_derive_cb,
        NULL,
        test_now_ms_cb,
        &ctx));
    assert(fido2_pin_set_plaintext(&engine.pin, store_dir, "123456") == FIDO2_OK);
    assert(fido2_uv_pin_set(&engine.pin, store_dir, "UDLR") == FIDO2_OK);
    assert(fido2_engine_set_always_uv(&engine, true));
    assert(engine.state.pin_set && engine.state.uv_pin_set);

    Fido2CredentialRecord rec;
    const uint8_t uid[] = {0xAA, 0xBB, 0xCC};
    assert(passkey_store_prepare_credential(
        &rec, "rollback.example", uid, sizeof(uid), "alice", "Alice", true, 1, false));
    assert(passkey_store_add(&engine.store, store_dir, &rec));
    fido2_engine_deinit(&engine);

    assert(unlink(pin_path) == 0);
    assert(unlink(uv_pin_path) == 0);

    Fido2Engine engine2;
    assert(fido2_engine_init(
        &engine2,
        store_dir,
        test_approval_cb,
        test_counter_next_cb,
        test_legacy_derive_cb,
        NULL,
        test_now_ms_cb,
        &ctx));
    assert(fido2_engine_is_rollback_detected(&engine2));
    assert(fido2_pin_is_set(&engine2.pin));
    assert(fido2_uv_pin_is_set(&engine2.pin));
    assert(engine2.store.count == 0);

    rlen = fido2_engine_handle_cbor(&engine2, toggle_req, toggle_len, resp, sizeof(resp));
    assert(rlen == 1 && resp[0] == FIDO2_ERR_OPERATION_DENIED);
    rlen = fido2_engine_handle_cbor(&engine2, setpin_req, setpin_len, resp, sizeof(resp));
    assert(rlen == 1 && resp[0] == FIDO2_ERR_OPERATION_DENIED);
    rlen = fido2_engine_handle_cbor(&engine2, ga_req, ga_len, resp, sizeof(resp));
    assert(rlen == 1 && resp[0] == FIDO2_ERR_OPERATION_DENIED);

    /* Factory reset recovers cleanly and persists cleared flags across reboot */
    assert(fido2_engine_wipe_and_reset(&engine2));
    assert(!fido2_engine_is_rollback_detected(&engine2));
    assert(!fido2_pin_is_set(&engine2.pin));
    assert(!fido2_uv_pin_is_set(&engine2.pin));
    assert(!engine2.state.pin_set && !engine2.state.uv_pin_set);
    fido2_engine_deinit(&engine2);

    assert(fido2_engine_init(
        &engine2,
        store_dir,
        test_approval_cb,
        test_counter_next_cb,
        test_legacy_derive_cb,
        NULL,
        test_now_ms_cb,
        &ctx));
    assert(!fido2_engine_is_rollback_detected(&engine2));

    /* 2. Deleting only pin.dat triggers rollback_detected */
    assert(fido2_pin_set_plaintext(&engine2.pin, store_dir, "123456") == FIDO2_OK);
    fido2_engine_deinit(&engine2);
    assert(unlink(pin_path) == 0);

    assert(fido2_engine_init(
        &engine2,
        store_dir,
        test_approval_cb,
        test_counter_next_cb,
        test_legacy_derive_cb,
        NULL,
        test_now_ms_cb,
        &ctx));
    assert(fido2_engine_is_rollback_detected(&engine2));
    assert(fido2_pin_is_set(&engine2.pin));
    rlen = fido2_engine_handle_cbor(&engine2, ga_req, ga_len, resp, sizeof(resp));
    assert(rlen == 1 && resp[0] == FIDO2_ERR_OPERATION_DENIED);
    assert(fido2_engine_wipe_and_reset(&engine2));

    /* 3. Deleting only uv_pin.dat triggers rollback_detected */
    assert(fido2_uv_pin_set(&engine2.pin, store_dir, "UDLR") == FIDO2_OK);
    fido2_engine_deinit(&engine2);
    assert(unlink(uv_pin_path) == 0);

    assert(fido2_engine_init(
        &engine2,
        store_dir,
        test_approval_cb,
        test_counter_next_cb,
        test_legacy_derive_cb,
        NULL,
        test_now_ms_cb,
        &ctx));
    assert(fido2_engine_is_rollback_detected(&engine2));
    assert(fido2_uv_pin_is_set(&engine2.pin));
    rlen = fido2_engine_handle_cbor(&engine2, ga_req, ga_len, resp, sizeof(resp));
    assert(rlen == 1 && resp[0] == FIDO2_ERR_OPERATION_DENIED);
    assert(fido2_engine_wipe_and_reset(&engine2));

    /* 4. Tampering with pin.dat triggers rollback_detected */
    assert(fido2_pin_set_plaintext(&engine2.pin, store_dir, "123456") == FIDO2_OK);
    fido2_engine_deinit(&engine2);
    uint8_t raw[128];
    FILE* f = fopen(pin_path, "rb");
    assert(f != NULL);
    size_t n = fread(raw, 1, sizeof(raw), f);
    fclose(f);
    assert(n > 24);
    raw[20] ^= 0xFF;
    f = fopen(pin_path, "wb");
    assert(f != NULL);
    assert(fwrite(raw, 1, n, f) == n);
    fclose(f);

    assert(fido2_engine_init(
        &engine2,
        store_dir,
        test_approval_cb,
        test_counter_next_cb,
        test_legacy_derive_cb,
        NULL,
        test_now_ms_cb,
        &ctx));
    assert(fido2_engine_is_rollback_detected(&engine2));
    assert(fido2_pin_is_set(&engine2.pin));
    assert(fido2_engine_wipe_and_reset(&engine2));

    /* 5. Legitimate fido2_uv_pin_clear does NOT trigger rollback_detected */
    assert(fido2_uv_pin_set(&engine2.pin, store_dir, "UDLR") == FIDO2_OK);
    assert(engine2.state.uv_pin_set);
    assert(fido2_uv_pin_clear(&engine2.pin, store_dir));
    assert(!fido2_uv_pin_is_set(&engine2.pin));
    assert(!engine2.state.uv_pin_set);
    fido2_engine_deinit(&engine2);

    assert(fido2_engine_init(
        &engine2,
        store_dir,
        test_approval_cb,
        test_counter_next_cb,
        test_legacy_derive_cb,
        NULL,
        test_now_ms_cb,
        &ctx));
    assert(!fido2_engine_is_rollback_detected(&engine2));
    assert(!fido2_uv_pin_is_set(&engine2.pin));
    assert(!engine2.state.uv_pin_set);

    /* 6. Upgrade migration from legacy V2 /int state (reserved=0, V2 RTC tag) backfills PIN flags */
    assert(fido2_pin_set_plaintext(&engine2.pin, store_dir, "123456") == FIDO2_OK);
    assert(fido2_uv_pin_set(&engine2.pin, store_dir, "UDLR") == FIDO2_OK);
    uint32_t gen = engine2.state.generation;
    uint32_t floor = engine2.state.counter_floor;
    uint8_t min_pin = engine2.state.min_pin_length;
    fido2_engine_deinit(&engine2);

    /* Craft legacy V2 /int/.u2f_passkey.state with state_v2_init=1, pin_set=0, uv_pin_set=0 */
    typedef struct {
        uint32_t magic;
        uint32_t generation;
        uint32_t counter_floor;
        uint8_t pin_retries;
        uint8_t pin_locked_out;
        uint8_t always_uv;
        uint8_t warning_seen;
        uint8_t min_pin_length;
        uint8_t uv_pin_retries;
        uint8_t uv_pin_locked_out;
        uint8_t state_v2_init;
        uint8_t reserved[12];
    } LegacyV2Plain;
    typedef struct {
        uint8_t iv[FIDO2_WRAP_IV_LEN];
        uint8_t sealed[32];
        uint8_t tag[12];
    } LegacyV2File;

    LegacyV2Plain v2_plain = {
        .magic = 0x55324653UL,
        .generation = gen,
        .counter_floor = floor,
        .pin_retries = FIDO2_PIN_RETRIES_MAX,
        .pin_locked_out = 0,
        .always_uv = 0,
        .warning_seen = 0,
        .min_pin_length = min_pin,
        .uv_pin_retries = FIDO2_UV_PIN_RETRIES_MAX,
        .uv_pin_locked_out = 0,
        .state_v2_init = 1U,
    };
    LegacyV2File v2_file = {0};
    fido2_crypto_random(v2_file.iv, sizeof(v2_file.iv));
    assert(fido2_crypto_enclave_seal(
        v2_file.iv, (const uint8_t*)&v2_plain, v2_file.sealed, sizeof(v2_plain)));

    /* Derive the same MAC key used by passkey_store.c */
    static const uint8_t domain_iv[FIDO2_WRAP_IV_LEN] = {
        'F', 'P', 'K', '2', '_', 'M', 'A', 'C', '_', 'K', 'E', 'Y', '_', 'I', 'V', 0};
    static const uint8_t domain_const[32] = {'F', 'I', 'D', 'O', '2', '_', 'P', 'A', 'S', 'S', 'K',
                                             'E', 'Y', '_', 'S', 'T', 'O', 'R', 'E', '_', 'M', 'A',
                                             'C', '_', 'K', 'E', 'Y', '_', 'V', '2', 0,   0};
    uint8_t mac_key[32];
    assert(fido2_crypto_enclave_seal(domain_iv, domain_const, mac_key, sizeof(mac_key)));
    uint8_t digest[32];
    assert(fido2_crypto_hmac_sha256(
        mac_key,
        sizeof(mac_key),
        (const uint8_t*)&v2_file,
        sizeof(v2_file.iv) + sizeof(v2_file.sealed),
        digest));
    memcpy(v2_file.tag, digest, sizeof(v2_file.tag));

    f = fopen(state_path, "wb");
    assert(f != NULL);
    assert(fwrite(&v2_file, 1, sizeof(v2_file), f) == sizeof(v2_file));
    fclose(f);

    /* Compute legacy V2 RTC anchor tag (26 bytes, "RTC_ANCHOR_V2") */
    uint8_t rtc_msg[26];
    memcpy(rtc_msg, "RTC_ANCHOR_V2", 13);
    rtc_msg[13] = (uint8_t)gen;
    rtc_msg[14] = (uint8_t)(gen >> 8);
    rtc_msg[15] = (uint8_t)(gen >> 16);
    rtc_msg[16] = (uint8_t)(gen >> 24);
    rtc_msg[17] = (uint8_t)floor;
    rtc_msg[18] = (uint8_t)(floor >> 8);
    rtc_msg[19] = (uint8_t)(floor >> 16);
    rtc_msg[20] = (uint8_t)(floor >> 24);
    rtc_msg[21] = FIDO2_PIN_RETRIES_MAX;
    rtc_msg[22] = 0;
    rtc_msg[23] = FIDO2_UV_PIN_RETRIES_MAX;
    rtc_msg[24] = 0;
    rtc_msg[25] = min_pin;
    assert(fido2_crypto_hmac_sha256(mac_key, sizeof(mac_key), rtc_msg, sizeof(rtc_msg), digest));
    uint32_t v2_rtc_tag = (uint32_t)digest[0] | ((uint32_t)digest[1] << 8) |
                          ((uint32_t)digest[2] << 16) | ((uint32_t)digest[3] << 24);
    hctx.rtc_regs[0] = ((gen & 0x000FFFFFUL) << 12) | ((uint32_t)FIDO2_UV_PIN_RETRIES_MAX << 8) |
                       ((uint32_t)FIDO2_PIN_RETRIES_MAX << 4) | 0x1UL;
    hctx.rtc_regs[1] = v2_rtc_tag;

    /* First boot after upgrade: no false rollback, PIN flags backfilled */
    assert(fido2_engine_init(
        &engine2,
        store_dir,
        test_approval_cb,
        test_counter_next_cb,
        test_legacy_derive_cb,
        NULL,
        test_now_ms_cb,
        &ctx));
    assert(!fido2_engine_is_rollback_detected(&engine2));
    assert(fido2_pin_is_set(&engine2.pin));
    assert(fido2_uv_pin_is_set(&engine2.pin));
    assert(engine2.state.pin_set);
    assert(engine2.state.uv_pin_set);
    fido2_engine_deinit(&engine2);

    /* Subsequent deletion of pin.dat is now caught! */
    assert(unlink(pin_path) == 0);
    assert(fido2_engine_init(
        &engine2,
        store_dir,
        test_approval_cb,
        test_counter_next_cb,
        test_legacy_derive_cb,
        NULL,
        test_now_ms_cb,
        &ctx));
    assert(fido2_engine_is_rollback_detected(&engine2));
    assert(fido2_pin_is_set(&engine2.pin));

    fido2_engine_deinit(&engine2);
    passkey_store_set_host_test_env(NULL, NULL, NULL, NULL);
}

static size_t build_hmac_secret_get_assert_req(
    uint8_t* out,
    size_t cap,
    const char* rp_id,
    const uint8_t client_hash[32],
    bool has_up_opt,
    bool up_val,
    const uint8_t* plat_x,
    const uint8_t* plat_y,
    const uint8_t* salt_enc,
    size_t salt_enc_len,
    const uint8_t* salt_auth,
    size_t salt_auth_len,
    uint64_t hmac_proto,
    const uint8_t* pin_auth,
    size_t pin_auth_len,
    uint64_t pin_proto) {
    Fido2CborEncoder enc;
    assert(fido2_cbor_encoder_init(&enc, out + 1, cap - 1));
    out[0] = Fido2CmdGetAssertion;
    bool has_hmac = (plat_x != NULL);
    size_t pairs = 2U + (has_hmac ? 1U : 0U) + (has_up_opt ? 1U : 0U) + (pin_auth ? 2U : 0U);
    assert(fido2_cbor_encode_map(&enc, pairs));
    assert(fido2_cbor_encode_uint(&enc, 0x01) && fido2_cbor_encode_text(&enc, rp_id));
    assert(fido2_cbor_encode_uint(&enc, 0x02) && fido2_cbor_encode_bytes(&enc, client_hash, 32));
    if(has_hmac) {
        assert(fido2_cbor_encode_uint(&enc, 0x04) && fido2_cbor_encode_map(&enc, 1));
        assert(fido2_cbor_encode_text(&enc, "hmac-secret") && fido2_cbor_encode_map(&enc, 4));
        assert(
            fido2_cbor_encode_uint(&enc, 0x01) &&
            fido2_cbor_encode_p256_cose_key(&enc, -25, plat_x, 32, plat_y, 32));
        assert(
            fido2_cbor_encode_uint(&enc, 0x02) &&
            fido2_cbor_encode_bytes(&enc, salt_enc, salt_enc_len));
        assert(
            fido2_cbor_encode_uint(&enc, 0x03) &&
            fido2_cbor_encode_bytes(&enc, salt_auth, salt_auth_len));
        assert(fido2_cbor_encode_uint(&enc, 0x04) && fido2_cbor_encode_uint(&enc, hmac_proto));
    }
    if(has_up_opt) {
        assert(
            fido2_cbor_encode_uint(&enc, 0x05) && fido2_cbor_encode_map(&enc, 1) &&
            fido2_cbor_encode_text(&enc, "up") && fido2_cbor_encode_bool(&enc, up_val));
    }
    if(pin_auth) {
        assert(
            fido2_cbor_encode_uint(&enc, 0x06) &&
            fido2_cbor_encode_bytes(&enc, pin_auth, pin_auth_len));
        assert(fido2_cbor_encode_uint(&enc, 0x07) && fido2_cbor_encode_uint(&enc, pin_proto));
    }
    return 1U + fido2_cbor_encoder_size(&enc);
}

static void parse_assertion_auth_data(
    const uint8_t* resp,
    size_t rlen,
    const uint8_t** out_ad,
    size_t* out_ad_len) {
    Fido2CborCursor cur;
    fido2_cbor_cursor_init(&cur, resp + 1, rlen - 1);
    size_t mp = 0;
    assert(fido2_cbor_read_map_start(&cur, &mp));
    *out_ad = NULL;
    *out_ad_len = 0;
    for(size_t i = 0; i < mp; i++) {
        uint64_t k = 0;
        assert(fido2_cbor_read_uint(&cur, &k));
        if(k == 0x02) {
            assert(fido2_cbor_read_bytes_ptr(&cur, out_ad, out_ad_len));
        } else {
            assert(fido2_cbor_skip(&cur));
        }
    }
    assert(*out_ad != NULL && *out_ad_len >= 37);
}

static void extract_hmac_secret_output(
    const uint8_t* resp,
    size_t rlen,
    uint8_t* out_enc,
    size_t out_cap,
    size_t* out_len) {
    assert(rlen > 1 && resp[0] == FIDO2_OK);
    const uint8_t* auth_data = NULL;
    size_t auth_len = 0;
    parse_assertion_auth_data(resp, rlen, &auth_data, &auth_len);
    assert(auth_len > 37 && (auth_data[32] & 0x80U) != 0);
    Fido2CborCursor ecur;
    fido2_cbor_cursor_init(&ecur, auth_data + 37, auth_len - 37);
    size_t emp = 0;
    assert(fido2_cbor_read_map_start(&ecur, &emp) && emp == 1);
    const uint8_t* ek = NULL;
    size_t ekl = 0;
    assert(
        fido2_cbor_read_text_ptr(&ecur, &ek, &ekl) && ekl == 11 &&
        memcmp(ek, "hmac-secret", 11) == 0);
    const uint8_t* ev = NULL;
    size_t evl = 0;
    assert(fido2_cbor_read_bytes_ptr(&ecur, &ev, &evl) && evl <= out_cap);
    memcpy(out_enc, ev, evl);
    *out_len = evl;
}

static void decrypt_hmac_secret_from_auth_data(
    const uint8_t* ad,
    size_t ad_len,
    const uint8_t aes_key[32],
    uint8_t out_secret[32]) {
    assert(ad_len > 37);
    assert((ad[32] & 0x80) != 0);
    Fido2CborCursor cur;
    fido2_cbor_cursor_init(&cur, ad + 37, ad_len - 37);
    size_t ep = 0;
    assert(fido2_cbor_read_map_start(&cur, &ep) && ep == 1);
    const uint8_t* ek = NULL;
    size_t ekl = 0;
    assert(
        fido2_cbor_read_text_ptr(&cur, &ek, &ekl) && ekl == 11 &&
        memcmp(ek, "hmac-secret", 11) == 0);
    const uint8_t* enc_out = NULL;
    size_t enc_out_len = 0;
    assert(fido2_cbor_read_bytes_ptr(&cur, &enc_out, &enc_out_len));
    size_t plain_len = 0;
    assert(
        fido2_pin_decrypt_with_protocol(
            FIDO2_PIN_PROTOCOL_V2, aes_key, enc_out, enc_out_len, out_secret, 32, &plain_len) &&
        plain_len == 32);
}

static void test_hmac_secret_and_pin_decrypt_capacity(void) {
    /* 1. Direct capacity checks on fido2_pin_decrypt_with_protocol */
    uint8_t key[32];
    memset(key, 0x42, sizeof(key));
    uint8_t plain_in[80];
    memset(plain_in, 'A', sizeof(plain_in));
    uint8_t enc_v1_80[80];
    size_t enc_len = 0;
    assert(fido2_pin_encrypt_with_protocol(
        FIDO2_PIN_PROTOCOL_V1,
        key,
        plain_in,
        sizeof(plain_in),
        enc_v1_80,
        sizeof(enc_v1_80),
        &enc_len));
    assert(enc_len == 80);

    uint8_t small_buf[64];
    size_t dec_len = 0;
    assert(!fido2_pin_decrypt_with_protocol(
        FIDO2_PIN_PROTOCOL_V1,
        key,
        enc_v1_80,
        sizeof(enc_v1_80),
        small_buf,
        sizeof(small_buf),
        &dec_len));

    uint8_t enc_v2_80[80];
    assert(fido2_pin_encrypt_with_protocol(
        FIDO2_PIN_PROTOCOL_V2, key, plain_in, 64, enc_v2_80, sizeof(enc_v2_80), &enc_len));
    assert(enc_len == 80);

    uint8_t tiny_buf[32];
    assert(!fido2_pin_decrypt_with_protocol(
        FIDO2_PIN_PROTOCOL_V2,
        key,
        enc_v2_80,
        sizeof(enc_v2_80),
        tiny_buf,
        sizeof(tiny_buf),
        &dec_len));
    assert(fido2_pin_decrypt_with_protocol(
        FIDO2_PIN_PROTOCOL_V2,
        key,
        enc_v2_80,
        sizeof(enc_v2_80),
        small_buf,
        sizeof(small_buf),
        &dec_len));
    assert(dec_len == 64 && memcmp(small_buf, plain_in, 64) == 0);

    /* 2. End-to-end GetAssertion hmac-secret tests under ASan/UBSan */
    char tmp_dir[] = "/tmp/fido2_hmac_test_XXXXXX";
    assert(mkdtemp(tmp_dir) != NULL);

    TestCtx ctx = {
        .counter = 0,
        .now_ms = 1000,
        .next_approval = Fido2ApprovalApproved,
        .uv_ctx = NULL,
    };
    memset(ctx.legacy_device_key, 0x33, sizeof(ctx.legacy_device_key));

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

    /* Create resident credential with hmac-secret extension enabled */
    uint8_t cdh[32];
    memset(cdh, 0xAB, sizeof(cdh));
    uint8_t uid[16] = {1, 2, 3, 4};
    uint8_t req[FIDO2_MAX_MSG_SIZE];
    uint8_t resp[FIDO2_MAX_MSG_SIZE];
    Fido2CborEncoder enc;
    assert(fido2_cbor_encoder_init(&enc, req + 1, sizeof(req) - 1));
    req[0] = Fido2CmdMakeCredential;
    assert(fido2_cbor_encode_map(&enc, 6));
    assert(fido2_cbor_encode_uint(&enc, 0x01) && fido2_cbor_encode_bytes(&enc, cdh, 32));
    assert(
        fido2_cbor_encode_uint(&enc, 0x02) && fido2_cbor_encode_map(&enc, 1) &&
        fido2_cbor_encode_text(&enc, "id") && fido2_cbor_encode_text(&enc, "hmac.example"));
    assert(
        fido2_cbor_encode_uint(&enc, 0x03) && fido2_cbor_encode_map(&enc, 2) &&
        fido2_cbor_encode_text(&enc, "id") && fido2_cbor_encode_bytes(&enc, uid, sizeof(uid)) &&
        fido2_cbor_encode_text(&enc, "name") && fido2_cbor_encode_text(&enc, "hmac_user"));
    assert(
        fido2_cbor_encode_uint(&enc, 0x04) && fido2_cbor_encode_array(&enc, 1) &&
        fido2_cbor_encode_map(&enc, 2) && fido2_cbor_encode_text(&enc, "type") &&
        fido2_cbor_encode_text(&enc, "public-key") && fido2_cbor_encode_text(&enc, "alg") &&
        fido2_cbor_encode_int(&enc, -7));
    assert(
        fido2_cbor_encode_uint(&enc, 0x06) && fido2_cbor_encode_map(&enc, 1) &&
        fido2_cbor_encode_text(&enc, "hmac-secret") && fido2_cbor_encode_bool(&enc, true));
    assert(
        fido2_cbor_encode_uint(&enc, 0x07) && fido2_cbor_encode_map(&enc, 1) &&
        fido2_cbor_encode_text(&enc, "rk") && fido2_cbor_encode_bool(&enc, true));
    size_t rlen = fido2_engine_handle_cbor(
        &engine, req, 1U + fido2_cbor_encoder_size(&enc), resp, sizeof(resp));
    assert(rlen > 1 && resp[0] == FIDO2_OK);

    /* Generate host key agreement pair and derive Protocol V1 and V2 shared keys */
    Fido2P256KeyAgreement host_ka;
    assert(fido2_crypto_p256_generate_keypair(
        host_ka.private_key, host_ka.public_x, host_ka.public_y));
    uint8_t raw_z[32];
    assert(fido2_crypto_p256_ecdh_raw(
        &host_ka, engine.pin.key_agreement.public_x, engine.pin.key_agreement.public_y, raw_z));

    uint8_t shared_key_v1[32];
    fido2_crypto_sha256(raw_z, sizeof(raw_z), shared_key_v1);

    uint8_t hmac_key_v2[32], aes_key_v2[32];
    assert(fido2_crypto_hkdf_sha256(
        NULL, 0, raw_z, sizeof(raw_z), (const uint8_t*)"CTAP2 HMAC key", 14, hmac_key_v2));
    assert(fido2_crypto_hkdf_sha256(
        NULL, 0, raw_z, sizeof(raw_z), (const uint8_t*)"CTAP2 AES key", 13, aes_key_v2));

    /* Regression: Protocol V1 with 80-byte saltEnc and valid saltAuth must return INVALID_LENGTH */
    uint8_t plain_80[80], salt_enc_80[80], zero_iv[16] = {0}, mac_full[32];
    memset(plain_80, 'A', sizeof(plain_80));
    assert(fido2_crypto_aes256_cbc_encrypt(
        shared_key_v1, zero_iv, plain_80, salt_enc_80, sizeof(plain_80)));
    assert(
        fido2_crypto_hmac_sha256(shared_key_v1, 32, salt_enc_80, sizeof(salt_enc_80), mac_full));
    size_t qlen = build_hmac_secret_get_assert_req(
        req,
        sizeof(req),
        "hmac.example",
        cdh,
        true,
        true,
        host_ka.public_x,
        host_ka.public_y,
        salt_enc_80,
        sizeof(salt_enc_80),
        mac_full,
        16,
        FIDO2_PIN_PROTOCOL_V1,
        NULL,
        0,
        0);
    rlen = fido2_engine_handle_cbor(&engine, req, qlen, resp, sizeof(resp));
    assert(rlen == 1 && resp[0] == FIDO2_ERR_INVALID_LENGTH);

    /* Invalid Protocol V1 lengths (16B, 48B) must also return INVALID_LENGTH */
    const size_t bad_v1_lens[] = {16, 48};
    for(size_t i = 0; i < sizeof(bad_v1_lens) / sizeof(bad_v1_lens[0]); i++) {
        size_t blen = bad_v1_lens[i];
        uint8_t bad_enc[48];
        assert(fido2_crypto_aes256_cbc_encrypt(shared_key_v1, zero_iv, plain_80, bad_enc, blen));
        assert(fido2_crypto_hmac_sha256(shared_key_v1, 32, bad_enc, blen, mac_full));
        qlen = build_hmac_secret_get_assert_req(
            req,
            sizeof(req),
            "hmac.example",
            cdh,
            true,
            true,
            host_ka.public_x,
            host_ka.public_y,
            bad_enc,
            blen,
            mac_full,
            16,
            FIDO2_PIN_PROTOCOL_V1,
            NULL,
            0,
            0);
        rlen = fido2_engine_handle_cbor(&engine, req, qlen, resp, sizeof(resp));
        assert(rlen == 1 && resp[0] == FIDO2_ERR_INVALID_LENGTH);
    }

    /* Invalid Protocol V2 lengths (32B, 64B) must return INVALID_LENGTH */
    const size_t bad_v2_lens[] = {16, 48};
    for(size_t i = 0; i < sizeof(bad_v2_lens) / sizeof(bad_v2_lens[0]); i++) {
        size_t pt_len = bad_v2_lens[i];
        uint8_t bad_enc[64];
        size_t bad_enc_len = 0;
        assert(fido2_pin_encrypt_with_protocol(
            FIDO2_PIN_PROTOCOL_V2,
            aes_key_v2,
            plain_80,
            pt_len,
            bad_enc,
            sizeof(bad_enc),
            &bad_enc_len));
        assert(fido2_crypto_hmac_sha256(hmac_key_v2, 32, bad_enc, bad_enc_len, mac_full));
        qlen = build_hmac_secret_get_assert_req(
            req,
            sizeof(req),
            "hmac.example",
            cdh,
            true,
            true,
            host_ka.public_x,
            host_ka.public_y,
            bad_enc,
            bad_enc_len,
            mac_full,
            32,
            FIDO2_PIN_PROTOCOL_V2,
            NULL,
            0,
            0);
        rlen = fido2_engine_handle_cbor(&engine, req, qlen, resp, sizeof(resp));
        assert(rlen == 1 && resp[0] == FIDO2_ERR_INVALID_LENGTH);
    }

    /* Valid 1-salt (32B) and 2-salt (64B) requests under both Protocol V1 and Protocol V2 */
    uint8_t salts[64];
    for(size_t i = 0; i < sizeof(salts); i++) {
        salts[i] = (uint8_t)(0x10U + i);
    }

    const size_t salt_lens[] = {32, 64};
    for(size_t i = 0; i < sizeof(salt_lens) / sizeof(salt_lens[0]); i++) {
        size_t slen = salt_lens[i];

        /* Protocol V1 (32B or 64B saltEnc) */
        uint8_t v1_salt_enc[64];
        size_t v1_salt_enc_len = 0;
        assert(fido2_pin_encrypt_with_protocol(
            FIDO2_PIN_PROTOCOL_V1,
            shared_key_v1,
            salts,
            slen,
            v1_salt_enc,
            sizeof(v1_salt_enc),
            &v1_salt_enc_len));
        assert(v1_salt_enc_len == slen);
        assert(
            fido2_crypto_hmac_sha256(shared_key_v1, 32, v1_salt_enc, v1_salt_enc_len, mac_full));
        qlen = build_hmac_secret_get_assert_req(
            req,
            sizeof(req),
            "hmac.example",
            cdh,
            true,
            true,
            host_ka.public_x,
            host_ka.public_y,
            v1_salt_enc,
            v1_salt_enc_len,
            mac_full,
            16,
            FIDO2_PIN_PROTOCOL_V1,
            NULL,
            0,
            0);
        rlen = fido2_engine_handle_cbor(&engine, req, qlen, resp, sizeof(resp));
        uint8_t out_enc_v1[FIDO2_HMAC_OUTPUT_MAX_LEN];
        size_t out_enc_v1_len = 0;
        extract_hmac_secret_output(resp, rlen, out_enc_v1, sizeof(out_enc_v1), &out_enc_v1_len);
        assert(out_enc_v1_len == slen);
        uint8_t out_plain_v1[64];
        size_t out_plain_v1_len = 0;
        assert(fido2_pin_decrypt_with_protocol(
            FIDO2_PIN_PROTOCOL_V1,
            shared_key_v1,
            out_enc_v1,
            out_enc_v1_len,
            out_plain_v1,
            sizeof(out_plain_v1),
            &out_plain_v1_len));
        assert(out_plain_v1_len == slen);

        /* Protocol V2 (48B or 80B saltEnc) */
        uint8_t v2_salt_enc[80];
        size_t v2_salt_enc_len = 0;
        assert(fido2_pin_encrypt_with_protocol(
            FIDO2_PIN_PROTOCOL_V2,
            aes_key_v2,
            salts,
            slen,
            v2_salt_enc,
            sizeof(v2_salt_enc),
            &v2_salt_enc_len));
        assert(v2_salt_enc_len == slen + FIDO2_PIN_IV_LEN);
        assert(fido2_crypto_hmac_sha256(hmac_key_v2, 32, v2_salt_enc, v2_salt_enc_len, mac_full));
        qlen = build_hmac_secret_get_assert_req(
            req,
            sizeof(req),
            "hmac.example",
            cdh,
            true,
            true,
            host_ka.public_x,
            host_ka.public_y,
            v2_salt_enc,
            v2_salt_enc_len,
            mac_full,
            32,
            FIDO2_PIN_PROTOCOL_V2,
            NULL,
            0,
            0);
        rlen = fido2_engine_handle_cbor(&engine, req, qlen, resp, sizeof(resp));
        uint8_t out_enc_v2[FIDO2_HMAC_OUTPUT_MAX_LEN];
        size_t out_enc_v2_len = 0;
        extract_hmac_secret_output(resp, rlen, out_enc_v2, sizeof(out_enc_v2), &out_enc_v2_len);
        assert(out_enc_v2_len == slen + FIDO2_PIN_IV_LEN);
        uint8_t out_plain_v2[64];
        size_t out_plain_v2_len = 0;
        assert(fido2_pin_decrypt_with_protocol(
            FIDO2_PIN_PROTOCOL_V2,
            aes_key_v2,
            out_enc_v2,
            out_enc_v2_len,
            out_plain_v2,
            sizeof(out_plain_v2),
            &out_plain_v2_len));
        assert(out_plain_v2_len == slen);
        assert(memcmp(out_plain_v1, out_plain_v2, slen) == 0);
    }

    fido2_engine_deinit(&engine);
}

static void test_hmac_secret_requires_up_or_uv(void) {
    char tmp_dir[] = "/tmp/u2f_hmac_up_uv_XXXXXX";
    assert(mkdtemp(tmp_dir) != NULL);

    char state_path[256];
    snprintf(state_path, sizeof(state_path), "%s/int.state", tmp_dir);
    char store_dir[256];
    snprintf(store_dir, sizeof(store_dir), "%s/store", tmp_dir);
    assert(mkdir(store_dir, 0700) == 0);
    passkey_store_set_host_test_env(state_path, NULL, NULL, NULL);

    TestCtx ctx = {
        .counter = 0,
        .now_ms = 5000,
        .next_approval = Fido2ApprovalApproved,
        .approval_calls = 0,
    };

    Fido2Engine engine;
    assert(fido2_engine_init(
        &engine,
        store_dir,
        test_approval_cb,
        test_counter_next_cb,
        test_legacy_derive_cb,
        NULL,
        test_now_ms_cb,
        &ctx));

    uint8_t req[1024];
    uint8_t resp[1100];
    uint8_t cdh[32];
    memset(cdh, 0xAB, sizeof(cdh));
    const uint8_t uid[] = {0x01, 0x02, 0x03, 0x04};

    /* 1. Enroll a discoverable credential with extensions: { "hmac-secret": true } */
    Fido2CborEncoder enc;
    assert(fido2_cbor_encoder_init(&enc, req + 1, sizeof(req) - 1));
    req[0] = Fido2CmdMakeCredential;
    assert(fido2_cbor_encode_map(&enc, 6));
    assert(fido2_cbor_encode_uint(&enc, 0x01) && fido2_cbor_encode_bytes(&enc, cdh, 32));
    assert(
        fido2_cbor_encode_uint(&enc, 0x02) && fido2_cbor_encode_map(&enc, 1) &&
        fido2_cbor_encode_text(&enc, "id") && fido2_cbor_encode_text(&enc, "hmac.example"));
    assert(
        fido2_cbor_encode_uint(&enc, 0x03) && fido2_cbor_encode_map(&enc, 2) &&
        fido2_cbor_encode_text(&enc, "id") && fido2_cbor_encode_bytes(&enc, uid, sizeof(uid)) &&
        fido2_cbor_encode_text(&enc, "name") && fido2_cbor_encode_text(&enc, "alice"));
    assert(
        fido2_cbor_encode_uint(&enc, 0x04) && fido2_cbor_encode_array(&enc, 1) &&
        fido2_cbor_encode_map(&enc, 2) && fido2_cbor_encode_text(&enc, "type") &&
        fido2_cbor_encode_text(&enc, "public-key") && fido2_cbor_encode_text(&enc, "alg") &&
        fido2_cbor_encode_int(&enc, -7));
    assert(
        fido2_cbor_encode_uint(&enc, 0x06) && fido2_cbor_encode_map(&enc, 1) &&
        fido2_cbor_encode_text(&enc, "hmac-secret") && fido2_cbor_encode_bool(&enc, true));
    assert(
        fido2_cbor_encode_uint(&enc, 0x07) && fido2_cbor_encode_map(&enc, 1) &&
        fido2_cbor_encode_text(&enc, "rk") && fido2_cbor_encode_bool(&enc, true));

    size_t rlen = fido2_engine_handle_cbor(
        &engine, req, 1 + fido2_cbor_encoder_size(&enc), resp, sizeof(resp));
    assert(rlen > 1 && resp[0] == FIDO2_OK);
    assert(engine.store.count == 1);

    /* Prepare platform ECDH keypair and Protocol 2 shared keys for hmac-secret */
    Fido2P256KeyAgreement plat_ka;
    assert(fido2_crypto_p256_generate_keypair(
        plat_ka.private_key, plat_ka.public_x, plat_ka.public_y));
    uint8_t raw_z[32];
    assert(fido2_crypto_p256_ecdh_raw(
        &plat_ka, engine.pin.key_agreement.public_x, engine.pin.key_agreement.public_y, raw_z));
    uint8_t hmac_key[32], aes_key[32];
    assert(fido2_crypto_hkdf_sha256(
        NULL, 0, raw_z, 32, (const uint8_t*)"CTAP2 HMAC key", 14, hmac_key));
    assert(fido2_crypto_hkdf_sha256(
        NULL, 0, raw_z, 32, (const uint8_t*)"CTAP2 AES key", 13, aes_key));

    uint8_t salt[32];
    memset(salt, 0x5C, sizeof(salt));
    uint8_t salt_enc[64];
    size_t salt_enc_len = 0;
    assert(fido2_pin_encrypt_with_protocol(
        FIDO2_PIN_PROTOCOL_V2,
        aes_key,
        salt,
        sizeof(salt),
        salt_enc,
        sizeof(salt_enc),
        &salt_enc_len));
    uint8_t salt_auth[32];
    assert(fido2_crypto_hmac_sha256(hmac_key, 32, salt_enc, salt_enc_len, salt_auth));

    /* 2. Silent GetAssertion (up: false, no UV) with hmac-secret MUST be rejected */
    ctx.approval_calls = 0;
    uint32_t counter_before = ctx.counter;
    size_t qlen = build_hmac_secret_get_assert_req(
        req,
        sizeof(req),
        "hmac.example",
        cdh,
        true,
        false,
        plat_ka.public_x,
        plat_ka.public_y,
        salt_enc,
        salt_enc_len,
        salt_auth,
        sizeof(salt_auth),
        FIDO2_PIN_PROTOCOL_V2,
        NULL,
        0,
        0);
    rlen = fido2_engine_handle_cbor(&engine, req, qlen, resp, sizeof(resp));
    assert(ctx.approval_calls == 0);
    assert(rlen == 1 && resp[0] == FIDO2_ERR_OPERATION_DENIED);
    assert(ctx.counter == counter_before);

    /* 3. Silent credential probe (up: false) WITHOUT hmac-secret still succeeds */
    ctx.approval_calls = 0;
    qlen = build_hmac_secret_get_assert_req(
        req,
        sizeof(req),
        "hmac.example",
        cdh,
        true,
        false,
        NULL,
        NULL,
        NULL,
        0,
        NULL,
        0,
        0,
        NULL,
        0,
        0);
    rlen = fido2_engine_handle_cbor(&engine, req, qlen, resp, sizeof(resp));
    assert(ctx.approval_calls == 0);
    assert(rlen > 1 && resp[0] == FIDO2_OK);
    const uint8_t* ad = NULL;
    size_t ad_len = 0;
    parse_assertion_auth_data(resp, rlen, &ad, &ad_len);
    assert(ad[32] == 0x00);

    /* 4. Normal GetAssertion (up: true) with hmac-secret succeeds and returns secret without UV */
    ctx.approval_calls = 0;
    qlen = build_hmac_secret_get_assert_req(
        req,
        sizeof(req),
        "hmac.example",
        cdh,
        true,
        true,
        plat_ka.public_x,
        plat_ka.public_y,
        salt_enc,
        salt_enc_len,
        salt_auth,
        sizeof(salt_auth),
        FIDO2_PIN_PROTOCOL_V2,
        NULL,
        0,
        0);
    rlen = fido2_engine_handle_cbor(&engine, req, qlen, resp, sizeof(resp));
    assert(ctx.approval_calls == 1);
    assert(rlen > 1 && resp[0] == FIDO2_OK);
    parse_assertion_auth_data(resp, rlen, &ad, &ad_len);
    assert(ad[32] == 0x81);
    uint8_t secret_no_uv[32];
    decrypt_hmac_secret_from_auth_data(ad, ad_len, aes_key, secret_no_uv);

    /* 5. GetAssertion (up: false) WITH valid pinUvAuthParam succeeds and returns UV secret */
    assert(fido2_pin_set_plaintext(&engine.pin, store_dir, "123456") == FIDO2_OK);
    uint8_t full_hash[32];
    fido2_crypto_sha256((const uint8_t*)"123456", 6, full_hash);
    uint8_t pin_hash_enc[32];
    size_t pin_hash_enc_len = 0;
    assert(fido2_pin_encrypt_with_protocol(
        FIDO2_PIN_PROTOCOL_V2,
        aes_key,
        full_hash,
        16,
        pin_hash_enc,
        sizeof(pin_hash_enc),
        &pin_hash_enc_len));

    assert(fido2_cbor_encoder_init(&enc, req + 1, sizeof(req) - 1));
    req[0] = Fido2CmdClientPin;
    assert(fido2_cbor_encode_map(&enc, 5));
    assert(
        fido2_cbor_encode_uint(&enc, 0x01) && fido2_cbor_encode_uint(&enc, FIDO2_PIN_PROTOCOL_V2));
    assert(fido2_cbor_encode_uint(&enc, 0x02) && fido2_cbor_encode_uint(&enc, 0x09));
    assert(
        fido2_cbor_encode_uint(&enc, 0x03) &&
        fido2_cbor_encode_p256_cose_key(&enc, -25, plat_ka.public_x, 32, plat_ka.public_y, 32));
    assert(
        fido2_cbor_encode_uint(&enc, 0x06) &&
        fido2_cbor_encode_bytes(&enc, pin_hash_enc, pin_hash_enc_len));
    assert(fido2_cbor_encode_uint(&enc, 0x09) && fido2_cbor_encode_uint(&enc, FIDO2_PIN_PERM_GA));
    rlen = fido2_engine_handle_cbor(
        &engine, req, 1 + fido2_cbor_encoder_size(&enc), resp, sizeof(resp));
    assert(rlen > 1 && resp[0] == FIDO2_OK);

    Fido2CborCursor cur;
    fido2_cbor_cursor_init(&cur, resp + 1, rlen - 1);
    size_t mp = 0;
    assert(fido2_cbor_read_map_start(&cur, &mp) && mp == 1);
    uint64_t tk = 0;
    const uint8_t* enc_tok = NULL;
    size_t enc_tok_len = 0;
    assert(fido2_cbor_read_uint(&cur, &tk) && tk == 0x02);
    assert(fido2_cbor_read_bytes_ptr(&cur, &enc_tok, &enc_tok_len));
    uint8_t pin_token[32];
    size_t pt_len = 0;
    assert(
        fido2_pin_decrypt_with_protocol(
            FIDO2_PIN_PROTOCOL_V2,
            aes_key,
            enc_tok,
            enc_tok_len,
            pin_token,
            sizeof(pin_token),
            &pt_len) &&
        pt_len == 32);

    uint8_t ga_pin_auth[32];
    assert(fido2_crypto_hmac_sha256(pin_token, 32, cdh, 32, ga_pin_auth));

    ctx.approval_calls = 0;
    qlen = build_hmac_secret_get_assert_req(
        req,
        sizeof(req),
        "hmac.example",
        cdh,
        true,
        false,
        plat_ka.public_x,
        plat_ka.public_y,
        salt_enc,
        salt_enc_len,
        salt_auth,
        sizeof(salt_auth),
        FIDO2_PIN_PROTOCOL_V2,
        ga_pin_auth,
        sizeof(ga_pin_auth),
        FIDO2_PIN_PROTOCOL_V2);
    rlen = fido2_engine_handle_cbor(&engine, req, qlen, resp, sizeof(resp));
    assert(ctx.approval_calls == 0);
    assert(rlen > 1 && resp[0] == FIDO2_OK);
    parse_assertion_auth_data(resp, rlen, &ad, &ad_len);
    assert(ad[32] == 0x84);
    uint8_t secret_with_uv[32];
    decrypt_hmac_secret_from_auth_data(ad, ad_len, aes_key, secret_with_uv);
    assert(memcmp(secret_no_uv, secret_with_uv, 32) != 0);

    fido2_engine_deinit(&engine);
    passkey_store_set_host_test_env(NULL, NULL, NULL, NULL);
}

static void test_enclave_mac_key_reuse(void) {
    char base_tmpl[] = "/tmp/u2f_reuse_XXXXXX";
    char* base_dir = mkdtemp(base_tmpl);
    assert(base_dir != NULL);

    char store_dir[256];
    char state_path[256];
    snprintf(store_dir, sizeof(store_dir), "%s/passkeys", base_dir);
    snprintf(state_path, sizeof(state_path), "%s/int_state.bin", base_dir);
    assert(mkdir(store_dir, 0700) == 0);

    HardeningHostCtx hctx = {0};
    passkey_store_set_host_test_env(state_path, hardening_rtc_get, hardening_rtc_set, &hctx);

    /* 1. Empty passkey directory performs zero MAC key derivations */
    Fido2CredentialStore store;
    fido2_crypto_test_reset_enclave_seal_count();
    assert(passkey_store_init(&store, store_dir));
    assert(store.count == 0);
    assert(fido2_crypto_test_get_enclave_seal_count() == 0);

    /* 2. Populate FIDO2_MAX_CREDENTIALS (32) passkeys and verify passkey_store_init derives MAC key once */
    for(size_t i = 0; i < FIDO2_MAX_CREDENTIALS; i++) {
        char rp_id[48];
        char user_name[48];
        uint8_t uid[4] = {(uint8_t)i, 0xA5, 0x5A, (uint8_t)(i ^ 0xFFU)};
        snprintf(rp_id, sizeof(rp_id), "rp%zu.example", i);
        snprintf(user_name, sizeof(user_name), "user%zu", i);

        Fido2CredentialRecord rec;
        assert(passkey_store_prepare_credential(
            &rec, rp_id, uid, sizeof(uid), user_name, user_name, true, 1, false));
        assert(passkey_store_add(&store, store_dir, &rec));
    }
    assert(store.count == FIDO2_MAX_CREDENTIALS);

    Fido2CredentialStore reloaded;
    fido2_crypto_test_reset_enclave_seal_count();
    assert(passkey_store_init(&reloaded, store_dir));
    assert(reloaded.count == FIDO2_MAX_CREDENTIALS);
    assert(fido2_crypto_test_get_enclave_seal_count() == 1);

    /* Spot-check single-record load still unseals properly with a stack-local MAC key */
    Fido2CredentialRecord loaded_rec;
    fido2_crypto_test_reset_enclave_seal_count();
    assert(passkey_store_load_by_index(&reloaded, store_dir, 0, &loaded_rec));
    assert(loaded_rec.in_use);
    assert(fido2_crypto_test_get_enclave_seal_count() == 1);

    /* 3. Fresh passkey_state_load derives MAC key once + seals state once = 2 enclave seals */
    PasskeyStoreState state;
    fido2_crypto_test_reset_enclave_seal_count();
    assert(passkey_state_load(&state));
    assert(state.initialized && !state.rollback_detected);
    assert(fido2_crypto_test_get_enclave_seal_count() == 2);

    /* 4. passkey_state_save derives MAC key once + seals state once = 2 enclave seals */
    state.counter_floor = 42;
    fido2_crypto_test_reset_enclave_seal_count();
    assert(passkey_state_save(&state));
    assert(fido2_crypto_test_get_enclave_seal_count() == 2);

    /* 5. Normal passkey_state_load shares MAC key between int_unseal and rtc_compute_tag = 1 enclave seal */
    PasskeyStoreState loaded_state;
    fido2_crypto_test_reset_enclave_seal_count();
    assert(passkey_state_load(&loaded_state));
    assert(loaded_state.initialized && !loaded_state.rollback_detected);
    assert(loaded_state.generation == state.generation);
    assert(loaded_state.counter_floor == 42);
    assert(fido2_crypto_test_get_enclave_seal_count() == 1);

    /* 6. Rollback when /int state is missing performs zero MAC key derivations */
    assert(unlink(state_path) == 0);
    PasskeyStoreState rollback_state;
    fido2_crypto_test_reset_enclave_seal_count();
    assert(passkey_state_load(&rollback_state));
    assert(rollback_state.initialized && rollback_state.rollback_detected);
    assert(fido2_crypto_test_get_enclave_seal_count() == 0);

    /* 7. Wipe all removes all .pk files */
    assert(passkey_store_wipe_all(&reloaded, store_dir));
    assert(reloaded.count == 0);
    Fido2CredentialStore after_wipe;
    fido2_crypto_test_reset_enclave_seal_count();
    assert(passkey_store_init(&after_wipe, store_dir));
    assert(after_wipe.count == 0);
    assert(fido2_crypto_test_get_enclave_seal_count() == 0);

    passkey_store_set_host_test_env(NULL, NULL, NULL, NULL);
}

int main(void) {
    test_cbor_codec();
    test_ctap2_full_flow();
    test_resident_overwrite_deferred();
    test_store_hardening();
    test_ctap21_features();
    test_hmac_secret_and_pin_decrypt_capacity();
    test_config_requires_auth();
    test_pin_anti_rollback();
    test_hmac_secret_requires_up_or_uv();
    test_enclave_mac_key_reuse();
    printf("u2f_ctap2 host tests passed!\n");
    return 0;
}
