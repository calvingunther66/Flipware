/*
 * FIDO2 / CTAP2.0 Engine for Flipware U2F app.
 * Adapted from ZeroFIDO (https://github.com/MinorGlitch/zerofido, commit 358ef94)
 * Copyright (C) 2026 Alex Stoyanov
 * Licensed under GPL-3.0-or-later.
 */

#include "ctap2.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "attestation.h"
#include "cbor.h"
#include "crypto.h"

static uint32_t fido2_now_ms(const Fido2Engine* engine) {
    return (engine && engine->now_ms_fn) ? engine->now_ms_fn(engine->cb_context) : 0;
}

static void fido2_write_be16(uint8_t* out, uint16_t v) {
    out[0] = (uint8_t)(v >> 8);
    out[1] = (uint8_t)v;
}

static void fido2_write_be32(uint8_t* out, uint32_t v) {
    out[0] = (uint8_t)(v >> 24);
    out[1] = (uint8_t)(v >> 16);
    out[2] = (uint8_t)(v >> 8);
    out[3] = (uint8_t)v;
}

static void fido2_cm_clear(Fido2Engine* engine) {
    engine->cm_rp_active = false;
    engine->cm_rp_count = 0;
    engine->cm_rp_pos = 0;
    engine->cm_cred_active = false;
    engine->cm_cred_count = 0;
    engine->cm_cred_pos = 0;
}

static uint8_t fido2_approval_to_status(Fido2ApprovalResult res);

static uint8_t fido2_engine_uv_prompt_cb(const char* rp_id, void* context) {
    Fido2Engine* engine = context;
    if(!engine) return FIDO2_ERR_OTHER;
    if(!fido2_uv_pin_is_set(&engine->pin)) return FIDO2_ERR_NOT_ALLOWED;
    if(!fido2_uv_pin_is_ready(&engine->pin)) return FIDO2_ERR_UV_BLOCKED;
    if(!engine->uv_input_fn) return FIDO2_ERR_OPERATION_DENIED;

    bool retry_warning = false;
    for(int attempt = 0; attempt < 3; attempt++) {
        uint8_t retries = fido2_uv_pin_get_retries(&engine->pin);
        if(retries == 0) return FIDO2_ERR_UV_BLOCKED;
        char seq[16] = {0};
        Fido2ApprovalResult res = engine->uv_input_fn(
            rp_id ? rp_id : "", retries, retry_warning, seq, sizeof(seq), engine->cb_context);
        if(res != Fido2ApprovalApproved) {
            fido2_crypto_secure_zero(seq, sizeof(seq));
            return fido2_approval_to_status(res);
        }
        uint8_t st = fido2_uv_pin_verify(&engine->pin, engine->store_dir, seq);
        fido2_crypto_secure_zero(seq, sizeof(seq));
        if(st == FIDO2_OK) return FIDO2_OK;
        if(st == FIDO2_ERR_UV_BLOCKED) return FIDO2_ERR_UV_BLOCKED;
        retry_warning = true;
    }
    return FIDO2_ERR_UV_INVALID;
}

static void fido2_queue_clear(Fido2Engine* engine) {
    engine->queue_active = false;
    engine->queue_count = 0;
    engine->queue_pos = 0;
    fido2_crypto_secure_zero(
        engine->queue_client_data_hash, sizeof(engine->queue_client_data_hash));
}

bool fido2_engine_init(
    Fido2Engine* engine,
    const char* store_dir,
    Fido2ApprovalFn approval_fn,
    Fido2CounterNextFn counter_fn,
    Fido2LegacyDeriveFn legacy_derive_fn,
    Fido2NotifyFn notify_success_fn,
    Fido2NowMsFn now_ms_fn,
    void* cb_context) {
    if(!engine || !store_dir) return false;
    memset(engine, 0, sizeof(*engine));
    strncpy(engine->store_dir, store_dir, sizeof(engine->store_dir) - 1);
    engine->approval_fn = approval_fn;
    engine->counter_fn = counter_fn;
    engine->legacy_derive_fn = legacy_derive_fn;
    engine->notify_success_fn = notify_success_fn;
    engine->now_ms_fn = now_ms_fn;
    engine->cb_context = cb_context;

    if(!passkey_state_load(&engine->state)) return false;
    if(!fido2_pin_init_with_state(&engine->pin, engine->store_dir, &engine->state)) return false;
    if(!engine->state.rollback_detected) {
        if(!passkey_store_init(&engine->store, engine->store_dir)) return false;
    }
    fido2_pin_set_uv_callback(&engine->pin, fido2_engine_uv_prompt_cb, engine);
    engine->usb_connect_ms = fido2_now_ms(engine);
    return true;
}

void fido2_engine_set_lock_callbacks(
    Fido2Engine* engine,
    Fido2IsLockedFn is_locked_fn,
    Fido2LockedNotifyFn locked_notify_fn) {
    if(!engine) return;
    engine->is_locked_fn = is_locked_fn;
    engine->locked_notify_fn = locked_notify_fn;
}

void fido2_engine_set_uv_callback(Fido2Engine* engine, Fido2UvInputFn uv_input_fn) {
    if(!engine) return;
    engine->uv_input_fn = uv_input_fn;
}

bool fido2_engine_is_rollback_detected(const Fido2Engine* engine) {
    return engine && engine->state.rollback_detected;
}

bool fido2_engine_get_always_uv(const Fido2Engine* engine) {
    return engine && engine->state.always_uv;
}

bool fido2_engine_set_always_uv(Fido2Engine* engine, bool always_uv) {
    if(!engine) return false;
    if(always_uv && !fido2_pin_is_set(&engine->pin) && !fido2_uv_pin_is_set(&engine->pin)) {
        return false;
    }
    engine->state.always_uv = always_uv;
    return passkey_state_save(&engine->state);
}

uint8_t fido2_engine_get_min_pin_length(const Fido2Engine* engine) {
    if(!engine || engine->state.min_pin_length < FIDO2_MIN_PIN_LENGTH) {
        return FIDO2_MIN_PIN_LENGTH;
    }
    return engine->state.min_pin_length;
}

bool fido2_engine_get_warning_seen(const Fido2Engine* engine) {
    return engine && engine->state.warning_seen;
}

bool fido2_engine_mark_warning_seen(Fido2Engine* engine) {
    if(!engine) return false;
    if(engine->state.warning_seen) return true;
    engine->state.warning_seen = true;
    return passkey_state_save(&engine->state);
}

bool fido2_engine_wipe_and_reset(Fido2Engine* engine) {
    if(!engine) return false;
    fido2_queue_clear(engine);
    fido2_cm_clear(engine);
    if(!passkey_store_wipe_all(&engine->store, engine->store_dir)) return false;
    if(!passkey_state_reset(&engine->state)) return false;
    if(!fido2_pin_init_with_state(&engine->pin, engine->store_dir, &engine->state)) return false;
    fido2_pin_set_uv_callback(&engine->pin, fido2_engine_uv_prompt_cb, engine);
    return true;
}

static uint32_t fido2_next_counter(Fido2Engine* engine) {
    uint32_t cnt = engine->counter_fn ? engine->counter_fn(engine->cb_context) : 1U;
    if(cnt == 0) return 0;
    if(cnt <= engine->state.counter_floor) {
        cnt = engine->state.counter_floor + 1U;
    }
    engine->state.counter_floor = cnt;
    if(!passkey_state_save(&engine->state)) return 0;
    return cnt;
}

void fido2_engine_deinit(Fido2Engine* engine) {
    if(!engine) return;
    fido2_queue_clear(engine);
    fido2_crypto_secure_zero(&engine->pin, sizeof(engine->pin));
}

void fido2_engine_on_usb_connect(Fido2Engine* engine) {
    if(!engine) return;
    engine->usb_connected = true;
    engine->usb_connect_ms = fido2_now_ms(engine);
    fido2_pin_reset_runtime(&engine->pin);
    fido2_queue_clear(engine);
    fido2_cm_clear(engine);
}

void fido2_engine_on_usb_disconnect(Fido2Engine* engine) {
    if(!engine) return;
    engine->usb_connected = false;
    fido2_pin_reset_runtime(&engine->pin);
    fido2_queue_clear(engine);
    fido2_cm_clear(engine);
}

static uint8_t fido2_approval_to_status(Fido2ApprovalResult res) {
    switch(res) {
    case Fido2ApprovalApproved:
        return FIDO2_OK;
    case Fido2ApprovalDenied:
        return FIDO2_ERR_OPERATION_DENIED;
    case Fido2ApprovalTimeout:
        return FIDO2_ERR_USER_ACTION_TIMEOUT;
    case Fido2ApprovalCanceled:
        return FIDO2_ERR_KEEPALIVE_CANCEL;
    default:
        return FIDO2_ERR_OPERATION_DENIED;
    }
}

static uint8_t fido2_request_approval(
    Fido2Engine* engine,
    Fido2PromptType type,
    const char* rp_id,
    const char* account) {
    if(!engine->approval_fn) return FIDO2_OK;
    return fido2_approval_to_status(engine->approval_fn(type, rp_id, account, engine->cb_context));
}

/* ---- getInfo (0x04) ---- */
static uint8_t
    fido2_handle_get_info(const Fido2Engine* engine, uint8_t* out, size_t cap, size_t* out_len) {
    Fido2CborEncoder enc;
    if(!fido2_cbor_encoder_init(&enc, out, cap)) return FIDO2_ERR_OTHER;

    if(!fido2_cbor_encode_map(&enc, 11)) return FIDO2_ERR_OTHER;

    /* 0x01: versions */
    if(!fido2_cbor_encode_uint(&enc, 0x01) || !fido2_cbor_encode_array(&enc, 3) ||
       !fido2_cbor_encode_text(&enc, "FIDO_2_1") || !fido2_cbor_encode_text(&enc, "FIDO_2_0") ||
       !fido2_cbor_encode_text(&enc, "U2F_V2")) {
        return FIDO2_ERR_OTHER;
    }

    /* 0x02: extensions */
    if(!fido2_cbor_encode_uint(&enc, 0x02) || !fido2_cbor_encode_array(&enc, 2) ||
       !fido2_cbor_encode_text(&enc, "credProtect") ||
       !fido2_cbor_encode_text(&enc, "hmac-secret")) {
        return FIDO2_ERR_OTHER;
    }

    /* 0x03: aaguid */
    if(!fido2_cbor_encode_uint(&enc, 0x03) ||
       !fido2_cbor_encode_bytes(&enc, fido2_attestation_get_aaguid(), FIDO2_AAGUID_LEN)) {
        return FIDO2_ERR_OTHER;
    }

    /* 0x04: options */
    if(!fido2_cbor_encode_uint(&enc, 0x04) || !fido2_cbor_encode_map(&enc, 9) ||
       !fido2_cbor_encode_text(&enc, "rk") || !fido2_cbor_encode_bool(&enc, true) ||
       !fido2_cbor_encode_text(&enc, "up") || !fido2_cbor_encode_bool(&enc, true) ||
       !fido2_cbor_encode_text(&enc, "uv") ||
       !fido2_cbor_encode_bool(&enc, fido2_uv_pin_is_ready(&engine->pin)) ||
       !fido2_cbor_encode_text(&enc, "plat") || !fido2_cbor_encode_bool(&enc, false) ||
       !fido2_cbor_encode_text(&enc, "alwaysUv") ||
       !fido2_cbor_encode_bool(&enc, engine->state.always_uv) ||
       !fido2_cbor_encode_text(&enc, "credMgmt") || !fido2_cbor_encode_bool(&enc, true) ||
       !fido2_cbor_encode_text(&enc, "authnrCfg") || !fido2_cbor_encode_bool(&enc, true) ||
       !fido2_cbor_encode_text(&enc, "clientPin") ||
       !fido2_cbor_encode_bool(&enc, fido2_pin_is_set(&engine->pin)) ||
       !fido2_cbor_encode_text(&enc, "pinUvAuthToken") || !fido2_cbor_encode_bool(&enc, true)) {
        return FIDO2_ERR_OTHER;
    }

    /* 0x05: maxMsgSize */
    if(!fido2_cbor_encode_uint(&enc, 0x05) || !fido2_cbor_encode_uint(&enc, FIDO2_MAX_MSG_SIZE)) {
        return FIDO2_ERR_OTHER;
    }

    /* 0x06: pinUvAuthProtocols */
    if(!fido2_cbor_encode_uint(&enc, 0x06) || !fido2_cbor_encode_array(&enc, 2) ||
       !fido2_cbor_encode_uint(&enc, FIDO2_PIN_PROTOCOL_V2) ||
       !fido2_cbor_encode_uint(&enc, FIDO2_PIN_PROTOCOL_V1)) {
        return FIDO2_ERR_OTHER;
    }

    /* 0x07: maxCredentialCountInList */
    if(!fido2_cbor_encode_uint(&enc, 0x07) ||
       !fido2_cbor_encode_uint(&enc, FIDO2_MAX_ALLOW_LIST)) {
        return FIDO2_ERR_OTHER;
    }

    /* 0x08: maxCredentialIdLength */
    if(!fido2_cbor_encode_uint(&enc, 0x08) ||
       !fido2_cbor_encode_uint(&enc, FIDO2_LEGACY_HANDLE_MAX_LEN)) {
        return FIDO2_ERR_OTHER;
    }

    /* 0x09: transports */
    if(!fido2_cbor_encode_uint(&enc, 0x09) || !fido2_cbor_encode_array(&enc, 1) ||
       !fido2_cbor_encode_text(&enc, "usb")) {
        return FIDO2_ERR_OTHER;
    }

    /* 0x0A: algorithms */
    if(!fido2_cbor_encode_uint(&enc, 0x0A) || !fido2_cbor_encode_array(&enc, 1) ||
       !fido2_cbor_encode_map(&enc, 2) || !fido2_cbor_encode_text(&enc, "alg") ||
       !fido2_cbor_encode_int(&enc, -7) || !fido2_cbor_encode_text(&enc, "type") ||
       !fido2_cbor_encode_text(&enc, "public-key")) {
        return FIDO2_ERR_OTHER;
    }

    /* 0x0D: minPINLength */
    if(!fido2_cbor_encode_uint(&enc, 0x0D) ||
       !fido2_cbor_encode_uint(&enc, fido2_engine_get_min_pin_length(engine))) {
        return FIDO2_ERR_OTHER;
    }

    *out_len = fido2_cbor_encoder_size(&enc);
    return FIDO2_OK;
}

/* ---- Shared descriptor list parser ---- */
static uint8_t fido2_parse_descriptor_list(
    Fido2CborCursor* cur,
    Fido2CredentialDescriptor* entries,
    size_t capacity,
    size_t* out_count) {
    size_t items = 0;
    if(!fido2_cbor_read_array_start(cur, &items)) return FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
    *out_count = 0;

    for(size_t i = 0; i < items; i++) {
        size_t pairs = 0;
        if(!fido2_cbor_read_map_start(cur, &pairs)) return FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
        bool has_type = false;
        bool is_pubkey = false;
        const uint8_t* id_ptr = NULL;
        size_t id_len = 0;
        for(size_t j = 0; j < pairs; j++) {
            const uint8_t* k = NULL;
            size_t k_len = 0;
            if(!fido2_cbor_read_text_ptr(cur, &k, &k_len)) return FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
            if(k_len == 4 && memcmp(k, "type", 4) == 0) {
                const uint8_t* t = NULL;
                size_t t_len = 0;
                if(!fido2_cbor_read_text_ptr(cur, &t, &t_len))
                    return FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
                has_type = true;
                is_pubkey = (t_len == 10 && memcmp(t, "public-key", 10) == 0);
            } else if(k_len == 2 && memcmp(k, "id", 2) == 0) {
                if(!fido2_cbor_read_bytes_ptr(cur, &id_ptr, &id_len))
                    return FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
            } else {
                if(!fido2_cbor_skip(cur)) return FIDO2_ERR_INVALID_CBOR;
            }
        }
        if(!has_type || !id_ptr) return FIDO2_ERR_MISSING_PARAMETER;
        if(is_pubkey && *out_count < capacity) {
            Fido2CredentialDescriptor* d = &entries[*out_count];
            if(id_len <= sizeof(d->id)) {
                memcpy(d->id, id_ptr, id_len);
                d->len = (uint8_t)id_len;
                d->truncated = false;
            } else {
                d->len = 0;
                d->truncated = true;
            }
            (*out_count)++;
        }
    }
    return FIDO2_OK;
}

static bool fido2_parse_cose_key_xy(
    Fido2CborCursor* cur,
    uint8_t out_x[FIDO2_PUBLIC_KEY_LEN],
    uint8_t out_y[FIDO2_PUBLIC_KEY_LEN]) {
    size_t pairs = 0;
    if(!fido2_cbor_read_map_start(cur, &pairs)) return false;
    bool has_x = false;
    bool has_y = false;
    bool ok_kty = false;
    bool ok_crv = false;
    for(size_t i = 0; i < pairs; i++) {
        int64_t key = 0;
        if(!fido2_cbor_read_int(cur, &key)) return false;
        if(key == 1) {
            int64_t v = 0;
            if(!fido2_cbor_read_int(cur, &v)) return false;
            ok_kty = (v == 2);
        } else if(key == -1) {
            int64_t v = 0;
            if(!fido2_cbor_read_int(cur, &v)) return false;
            ok_crv = (v == 1);
        } else if(key == -2) {
            const uint8_t* p = NULL;
            size_t n = 0;
            if(!fido2_cbor_read_bytes_ptr(cur, &p, &n) || n != FIDO2_PUBLIC_KEY_LEN) return false;
            memcpy(out_x, p, FIDO2_PUBLIC_KEY_LEN);
            has_x = true;
        } else if(key == -3) {
            const uint8_t* p = NULL;
            size_t n = 0;
            if(!fido2_cbor_read_bytes_ptr(cur, &p, &n) || n != FIDO2_PUBLIC_KEY_LEN) return false;
            memcpy(out_y, p, FIDO2_PUBLIC_KEY_LEN);
            has_y = true;
        } else {
            if(!fido2_cbor_skip(cur)) return false;
        }
    }
    return ok_kty && ok_crv && has_x && has_y;
}

/* ---- makeCredential (0x01) ---- */
typedef struct {
    uint8_t client_data_hash[FIDO2_CLIENT_DATA_HASH_LEN];
    bool has_client_data_hash;
    char rp_id[FIDO2_MAX_RP_ID_LEN];
    uint8_t user_id[FIDO2_MAX_USER_ID_LEN];
    size_t user_id_len;
    bool has_user_id;
    char user_name[FIDO2_MAX_USER_NAME_LEN];
    char user_display_name[FIDO2_MAX_DISPLAY_NAME_LEN];
    bool has_pubkey_params;
    bool es256_ok;
    Fido2CredentialDescriptor exclude[FIDO2_MAX_ALLOW_LIST];
    size_t exclude_count;
    bool has_rk;
    bool rk;
    bool has_up;
    bool up;
    bool has_uv;
    bool uv;
    bool has_cred_protect;
    uint8_t cred_protect;
    bool hmac_secret_req;
    const uint8_t* pin_auth;
    size_t pin_auth_len;
    bool has_pin_auth;
    uint64_t pin_protocol;
    bool has_pin_protocol;
    Fido2AttestationMode attest_mode;

    Fido2CredentialRecord record;
    uint8_t auth_data[384];
    uint8_t cert[FIDO2_ATTESTATION_CERT_MAX];
} MakeCredScratch;

static uint8_t fido2_handle_make_credential(
    Fido2Engine* engine,
    const uint8_t* req,
    size_t req_len,
    uint8_t* out,
    size_t cap,
    size_t* out_len) {
    MakeCredScratch* s = malloc(sizeof(MakeCredScratch));
    if(!s) return FIDO2_ERR_OTHER;
    memset(s, 0, sizeof(*s));
    s->up = true;
    s->cred_protect = FIDO2_CRED_PROTECT_UV_OPTIONAL;
    s->attest_mode = Fido2AttestNone;

    uint8_t status = FIDO2_ERR_OTHER;
    Fido2CborCursor cur;
    fido2_cbor_cursor_init(&cur, req, req_len);
    size_t pairs = 0;
    if(!fido2_cbor_read_map_start(&cur, &pairs)) {
        status = FIDO2_ERR_INVALID_CBOR;
        goto cleanup;
    }

    for(size_t i = 0; i < pairs; i++) {
        uint64_t key = 0;
        if(!fido2_cbor_read_uint(&cur, &key)) {
            status = FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
            goto cleanup;
        }
        switch(key) {
        case 0x01: {
            const uint8_t* p = NULL;
            size_t n = 0;
            if(!fido2_cbor_read_bytes_ptr(&cur, &p, &n)) {
                status = FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
                goto cleanup;
            }
            if(n != FIDO2_CLIENT_DATA_HASH_LEN) {
                status = FIDO2_ERR_INVALID_PARAMETER;
                goto cleanup;
            }
            memcpy(s->client_data_hash, p, n);
            s->has_client_data_hash = true;
            break;
        }
        case 0x02: {
            size_t rp_pairs = 0;
            if(!fido2_cbor_read_map_start(&cur, &rp_pairs)) {
                status = FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
                goto cleanup;
            }
            for(size_t j = 0; j < rp_pairs; j++) {
                const uint8_t* k = NULL;
                size_t kl = 0;
                if(!fido2_cbor_read_text_ptr(&cur, &k, &kl)) {
                    status = FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
                    goto cleanup;
                }
                if(kl == 2 && memcmp(k, "id", 2) == 0) {
                    const uint8_t* v = NULL;
                    size_t vl = 0;
                    if(!fido2_cbor_read_text_ptr(&cur, &v, &vl)) {
                        status = FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
                        goto cleanup;
                    }
                    if(vl == 0 || vl >= sizeof(s->rp_id)) {
                        status = FIDO2_ERR_INVALID_PARAMETER;
                        goto cleanup;
                    }
                    memcpy(s->rp_id, v, vl);
                    s->rp_id[vl] = '\0';
                } else {
                    if(!fido2_cbor_skip(&cur)) {
                        status = FIDO2_ERR_INVALID_CBOR;
                        goto cleanup;
                    }
                }
            }
            break;
        }
        case 0x03: {
            size_t u_pairs = 0;
            if(!fido2_cbor_read_map_start(&cur, &u_pairs)) {
                status = FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
                goto cleanup;
            }
            for(size_t j = 0; j < u_pairs; j++) {
                const uint8_t* k = NULL;
                size_t kl = 0;
                if(!fido2_cbor_read_text_ptr(&cur, &k, &kl)) {
                    status = FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
                    goto cleanup;
                }
                if(kl == 2 && memcmp(k, "id", 2) == 0) {
                    const uint8_t* v = NULL;
                    size_t vl = 0;
                    if(!fido2_cbor_read_bytes_ptr(&cur, &v, &vl)) {
                        status = FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
                        goto cleanup;
                    }
                    if(vl > sizeof(s->user_id)) {
                        status = FIDO2_ERR_INVALID_PARAMETER;
                        goto cleanup;
                    }
                    if(vl > 0) memcpy(s->user_id, v, vl);
                    s->user_id_len = vl;
                    s->has_user_id = true;
                } else if(kl == 4 && memcmp(k, "name", 4) == 0) {
                    const uint8_t* v = NULL;
                    size_t vl = 0;
                    if(!fido2_cbor_read_text_ptr(&cur, &v, &vl)) {
                        status = FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
                        goto cleanup;
                    }
                    size_t copy = vl < sizeof(s->user_name) - 1 ? vl : sizeof(s->user_name) - 1;
                    if(copy > 0) memcpy(s->user_name, v, copy);
                    s->user_name[copy] = '\0';
                } else if(kl == 11 && memcmp(k, "displayName", 11) == 0) {
                    const uint8_t* v = NULL;
                    size_t vl = 0;
                    if(!fido2_cbor_read_text_ptr(&cur, &v, &vl)) {
                        status = FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
                        goto cleanup;
                    }
                    size_t copy = vl < sizeof(s->user_display_name) - 1 ?
                                      vl :
                                      sizeof(s->user_display_name) - 1;
                    if(copy > 0) memcpy(s->user_display_name, v, copy);
                    s->user_display_name[copy] = '\0';
                } else {
                    if(!fido2_cbor_skip(&cur)) {
                        status = FIDO2_ERR_INVALID_CBOR;
                        goto cleanup;
                    }
                }
            }
            break;
        }
        case 0x04: {
            size_t items = 0;
            if(!fido2_cbor_read_array_start(&cur, &items)) {
                status = FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
                goto cleanup;
            }
            s->has_pubkey_params = true;
            for(size_t j = 0; j < items; j++) {
                size_t mp = 0;
                if(!fido2_cbor_read_map_start(&cur, &mp)) {
                    status = FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
                    goto cleanup;
                }
                bool is_pk = false;
                int64_t alg = 0;
                bool has_alg = false;
                for(size_t m = 0; m < mp; m++) {
                    const uint8_t* k = NULL;
                    size_t kl = 0;
                    if(!fido2_cbor_read_text_ptr(&cur, &k, &kl)) {
                        status = FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
                        goto cleanup;
                    }
                    if(kl == 4 && memcmp(k, "type", 4) == 0) {
                        const uint8_t* t = NULL;
                        size_t tl = 0;
                        if(!fido2_cbor_read_text_ptr(&cur, &t, &tl)) {
                            status = FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
                            goto cleanup;
                        }
                        is_pk = (tl == 10 && memcmp(t, "public-key", 10) == 0);
                    } else if(kl == 3 && memcmp(k, "alg", 3) == 0) {
                        if(!fido2_cbor_read_int(&cur, &alg)) {
                            status = FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
                            goto cleanup;
                        }
                        has_alg = true;
                    } else {
                        if(!fido2_cbor_skip(&cur)) {
                            status = FIDO2_ERR_INVALID_CBOR;
                            goto cleanup;
                        }
                    }
                }
                if(is_pk && has_alg && alg == -7) s->es256_ok = true;
            }
            break;
        }
        case 0x05:
            status = fido2_parse_descriptor_list(
                &cur, s->exclude, FIDO2_MAX_ALLOW_LIST, &s->exclude_count);
            if(status != FIDO2_OK) goto cleanup;
            break;
        case 0x06: {
            size_t ep = 0;
            if(!fido2_cbor_read_map_start(&cur, &ep)) {
                status = FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
                goto cleanup;
            }
            for(size_t j = 0; j < ep; j++) {
                const uint8_t* k = NULL;
                size_t kl = 0;
                if(!fido2_cbor_read_text_ptr(&cur, &k, &kl)) {
                    status = FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
                    goto cleanup;
                }
                if(kl == 11 && memcmp(k, "credProtect", 11) == 0) {
                    uint64_t v = 0;
                    if(!fido2_cbor_read_uint(&cur, &v) || v < FIDO2_CRED_PROTECT_UV_OPTIONAL ||
                       v > FIDO2_CRED_PROTECT_UV_REQUIRED) {
                        status = FIDO2_ERR_INVALID_PARAMETER;
                        goto cleanup;
                    }
                    s->has_cred_protect = true;
                    s->cred_protect = (uint8_t)v;
                } else if(kl == 11 && memcmp(k, "hmac-secret", 11) == 0) {
                    bool v = false;
                    if(!fido2_cbor_read_bool(&cur, &v)) {
                        status = FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
                        goto cleanup;
                    }
                    s->hmac_secret_req = v;
                } else {
                    if(!fido2_cbor_skip(&cur)) {
                        status = FIDO2_ERR_INVALID_CBOR;
                        goto cleanup;
                    }
                }
            }
            break;
        }
        case 0x07: {
            size_t op = 0;
            if(!fido2_cbor_read_map_start(&cur, &op)) {
                status = FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
                goto cleanup;
            }
            for(size_t j = 0; j < op; j++) {
                const uint8_t* k = NULL;
                size_t kl = 0;
                if(!fido2_cbor_read_text_ptr(&cur, &k, &kl)) {
                    status = FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
                    goto cleanup;
                }
                if(kl == 2 && memcmp(k, "rk", 2) == 0) {
                    if(!fido2_cbor_read_bool(&cur, &s->rk)) {
                        status = FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
                        goto cleanup;
                    }
                    s->has_rk = true;
                } else if(kl == 2 && memcmp(k, "up", 2) == 0) {
                    if(!fido2_cbor_read_bool(&cur, &s->up)) {
                        status = FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
                        goto cleanup;
                    }
                    s->has_up = true;
                } else if(kl == 2 && memcmp(k, "uv", 2) == 0) {
                    if(!fido2_cbor_read_bool(&cur, &s->uv)) {
                        status = FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
                        goto cleanup;
                    }
                    s->has_uv = true;
                } else {
                    if(!fido2_cbor_skip(&cur)) {
                        status = FIDO2_ERR_INVALID_CBOR;
                        goto cleanup;
                    }
                }
            }
            break;
        }
        case 0x08:
            if(!fido2_cbor_read_bytes_ptr(&cur, &s->pin_auth, &s->pin_auth_len)) {
                status = FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
                goto cleanup;
            }
            s->has_pin_auth = true;
            break;
        case 0x09:
            if(!fido2_cbor_read_uint(&cur, &s->pin_protocol)) {
                status = FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
                goto cleanup;
            }
            s->has_pin_protocol = true;
            break;
        case 0x0A: {
            size_t items = 0;
            if(!fido2_cbor_read_array_start(&cur, &items)) {
                status = FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
                goto cleanup;
            }
            for(size_t j = 0; j < items; j++) {
                const uint8_t* f = NULL;
                size_t fl = 0;
                if(!fido2_cbor_read_text_ptr(&cur, &f, &fl)) {
                    status = FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
                    goto cleanup;
                }
                if(fl == 6 && memcmp(f, "packed", 6) == 0) {
                    s->attest_mode = Fido2AttestPacked;
                }
            }
            break;
        }
        default:
            if(!fido2_cbor_skip(&cur)) {
                status = FIDO2_ERR_INVALID_CBOR;
                goto cleanup;
            }
            break;
        }
    }
    if(cur.ptr != cur.end) {
        status = FIDO2_ERR_INVALID_CBOR;
        goto cleanup;
    }

    if(!s->has_client_data_hash || !s->rp_id[0] || !s->has_user_id || !s->has_pubkey_params) {
        status = FIDO2_ERR_MISSING_PARAMETER;
        goto cleanup;
    }
    if(!s->es256_ok) {
        status = FIDO2_ERR_UNSUPPORTED_ALGORITHM;
        goto cleanup;
    }
    if(s->has_up && !s->up) {
        status = FIDO2_ERR_INVALID_OPTION;
        goto cleanup;
    }

    bool uv_verified = false;
    bool uv_did_up = false;
    if(s->has_pin_auth && s->pin_auth_len == 0) {
        status = fido2_request_approval(
            engine,
            Fido2PromptMakeCredential,
            s->rp_id,
            s->user_name[0] ? s->user_name : s->user_display_name);
        if(status == FIDO2_OK) {
            status = (fido2_pin_is_set(&engine->pin) || fido2_uv_pin_is_set(&engine->pin)) ?
                         FIDO2_ERR_PIN_INVALID :
                         FIDO2_ERR_PIN_NOT_SET;
        }
        goto cleanup;
    }

    if(s->has_pin_auth) {
        if(!fido2_pin_is_set(&engine->pin) && !fido2_uv_pin_is_set(&engine->pin)) {
            status = FIDO2_ERR_PIN_NOT_SET;
            goto cleanup;
        }
        if(!s->has_pin_protocol) {
            status = FIDO2_ERR_MISSING_PARAMETER;
            goto cleanup;
        }
        status = fido2_pin_verify_auth(
            &engine->pin,
            fido2_now_ms(engine),
            s->pin_protocol,
            s->client_data_hash,
            FIDO2_CLIENT_DATA_HASH_LEN,
            s->pin_auth,
            s->pin_auth_len,
            s->rp_id,
            FIDO2_PIN_PERM_MC);
        if(status != FIDO2_OK) goto cleanup;
        uv_verified = true;
    } else if((s->has_uv && s->uv) || engine->state.always_uv || fido2_pin_is_set(&engine->pin)) {
        if(fido2_uv_pin_is_ready(&engine->pin) &&
           ((s->has_uv && s->uv) || engine->state.always_uv || !fido2_pin_is_set(&engine->pin))) {
            status = fido2_engine_uv_prompt_cb(s->rp_id, engine);
            if(status == FIDO2_OK) {
                uv_verified = true;
                uv_did_up = true;
            } else if(status == FIDO2_ERR_UV_BLOCKED && fido2_pin_is_set(&engine->pin)) {
                status = FIDO2_ERR_PIN_REQUIRED;
                goto cleanup;
            } else {
                goto cleanup;
            }
        } else if(fido2_pin_is_set(&engine->pin)) {
            status = FIDO2_ERR_PIN_REQUIRED;
            goto cleanup;
        } else if(s->has_uv && s->uv) {
            status = fido2_uv_pin_is_set(&engine->pin) ? FIDO2_ERR_UV_BLOCKED :
                                                         FIDO2_ERR_UNSUPPORTED_OPTION;
            goto cleanup;
        } else {
            status = FIDO2_ERR_PIN_REQUIRED;
            goto cleanup;
        }
    }

    /* Check excludeList (both passkeys and legacy U2F handles) */
    uint8_t rp_hash[32];
    fido2_crypto_sha256((const uint8_t*)s->rp_id, strlen(s->rp_id), rp_hash);
    bool excluded = false;
    for(size_t i = 0; i < s->exclude_count && !excluded; i++) {
        if(s->exclude[i].truncated) continue;
        size_t idx = 0;
        if(passkey_store_find_by_id(&engine->store, s->exclude[i].id, s->exclude[i].len, &idx) &&
           memcmp(engine->store.entries[idx].rp_id_hash, rp_hash, 32) == 0) {
            excluded = true;
        } else if(engine->legacy_derive_fn) {
            uint8_t tmp_priv[32];
            if(engine->legacy_derive_fn(
                   s->exclude[i].id, s->exclude[i].len, rp_hash, tmp_priv, engine->cb_context)) {
                fido2_crypto_secure_zero(tmp_priv, sizeof(tmp_priv));
                excluded = true;
            }
        }
    }
    if(excluded) {
        status = fido2_request_approval(
            engine,
            Fido2PromptMakeCredential,
            s->rp_id,
            s->user_name[0] ? s->user_name : s->user_display_name);
        if(status == FIDO2_OK) status = FIDO2_ERR_CREDENTIAL_EXCLUDED;
        goto cleanup;
    }

    if(engine->store.count >= FIDO2_MAX_CREDENTIALS &&
       (!s->rk || !passkey_store_has_resident_for_user(
                      &engine->store, engine->store_dir, s->rp_id, s->user_id, s->user_id_len))) {
        status = FIDO2_ERR_KEY_STORE_FULL;
        goto cleanup;
    }

    if(!uv_did_up) {
        status = fido2_request_approval(
            engine,
            Fido2PromptMakeCredential,
            s->rp_id,
            s->user_name[0] ? s->user_name : s->user_display_name);
        if(status != FIDO2_OK) goto cleanup;
    }

    if(!passkey_store_prepare_credential(
           &s->record,
           s->rp_id,
           s->user_id,
           s->user_id_len,
           s->user_name,
           s->user_display_name,
           s->rk,
           s->cred_protect,
           s->hmac_secret_req)) {
        status = FIDO2_ERR_OTHER;
        goto cleanup;
    }

    uint32_t sign_count = fido2_next_counter(engine);
    if(sign_count == 0) {
        status = FIDO2_ERR_OTHER;
        goto cleanup;
    }

    /* Encode COSE public key */
    uint8_t cose[96];
    Fido2CborEncoder cose_enc;
    fido2_cbor_encoder_init(&cose_enc, cose, sizeof(cose));
    if(!fido2_cbor_encode_p256_cose_key(
           &cose_enc,
           -7,
           s->record.public_x,
           FIDO2_PUBLIC_KEY_LEN,
           s->record.public_y,
           FIDO2_PUBLIC_KEY_LEN)) {
        status = FIDO2_ERR_OTHER;
        goto cleanup;
    }
    size_t cose_len = fido2_cbor_encoder_size(&cose_enc);

    /* Encode extensions for authData */
    uint8_t ext_buf[64];
    size_t ext_len = 0;
    size_t ext_pairs = (s->has_cred_protect ? 1U : 0U) + (s->hmac_secret_req ? 1U : 0U);
    if(ext_pairs > 0) {
        Fido2CborEncoder ext_enc;
        fido2_cbor_encoder_init(&ext_enc, ext_buf, sizeof(ext_buf));
        fido2_cbor_encode_map(&ext_enc, ext_pairs);
        if(s->has_cred_protect) {
            fido2_cbor_encode_text(&ext_enc, "credProtect");
            fido2_cbor_encode_uint(&ext_enc, s->cred_protect);
        }
        if(s->hmac_secret_req) {
            fido2_cbor_encode_text(&ext_enc, "hmac-secret");
            fido2_cbor_encode_bool(&ext_enc, true);
        }
        ext_len = fido2_cbor_encoder_size(&ext_enc);
    }

    /* Build authenticatorData */
    size_t ad_len = 0;
    memcpy(s->auth_data + ad_len, rp_hash, 32);
    ad_len += 32;
    uint8_t flags = 0x01 | 0x40; /* UP | AT */
    if(uv_verified) flags |= 0x04;
    if(ext_len > 0) flags |= 0x80;
    s->auth_data[ad_len++] = flags;
    fido2_write_be32(s->auth_data + ad_len, sign_count);
    ad_len += 4;
    memcpy(s->auth_data + ad_len, fido2_attestation_get_aaguid(), FIDO2_AAGUID_LEN);
    ad_len += FIDO2_AAGUID_LEN;
    fido2_write_be16(s->auth_data + ad_len, (uint16_t)s->record.credential_id_len);
    ad_len += 2;
    memcpy(s->auth_data + ad_len, s->record.credential_id, s->record.credential_id_len);
    ad_len += s->record.credential_id_len;
    memcpy(s->auth_data + ad_len, cose, cose_len);
    ad_len += cose_len;
    if(ext_len > 0) {
        memcpy(s->auth_data + ad_len, ext_buf, ext_len);
        ad_len += ext_len;
    }

    /* Encode CTAP2 makeCredential response */
    Fido2CborEncoder resp_enc;
    if(!fido2_cbor_encoder_init(&resp_enc, out, cap) || !fido2_cbor_encode_map(&resp_enc, 3)) {
        status = FIDO2_ERR_OTHER;
        goto cleanup;
    }
    if(s->attest_mode == Fido2AttestPacked) {
        uint8_t sig[72];
        size_t sig_len = 0;
        size_t cert_len = 0;
        if(!fido2_attestation_sign_parts(
               engine->store_dir,
               s->auth_data,
               ad_len,
               s->client_data_hash,
               FIDO2_CLIENT_DATA_HASH_LEN,
               sig,
               sizeof(sig),
               &sig_len) ||
           !fido2_attestation_load_cert_der(
               engine->store_dir, s->cert, sizeof(s->cert), &cert_len)) {
            status = FIDO2_ERR_OTHER;
            goto cleanup;
        }
        if(!fido2_cbor_encode_uint(&resp_enc, 0x01) ||
           !fido2_cbor_encode_text(&resp_enc, "packed") ||
           !fido2_cbor_encode_uint(&resp_enc, 0x02) ||
           !fido2_cbor_encode_bytes(&resp_enc, s->auth_data, ad_len) ||
           !fido2_cbor_encode_uint(&resp_enc, 0x03) || !fido2_cbor_encode_map(&resp_enc, 3) ||
           !fido2_cbor_encode_text(&resp_enc, "alg") || !fido2_cbor_encode_int(&resp_enc, -7) ||
           !fido2_cbor_encode_text(&resp_enc, "sig") ||
           !fido2_cbor_encode_bytes(&resp_enc, sig, sig_len) ||
           !fido2_cbor_encode_text(&resp_enc, "x5c") || !fido2_cbor_encode_array(&resp_enc, 1) ||
           !fido2_cbor_encode_bytes(&resp_enc, s->cert, cert_len)) {
            status = FIDO2_ERR_OTHER;
            goto cleanup;
        }
    } else {
        if(!fido2_cbor_encode_uint(&resp_enc, 0x01) ||
           !fido2_cbor_encode_text(&resp_enc, "none") ||
           !fido2_cbor_encode_uint(&resp_enc, 0x02) ||
           !fido2_cbor_encode_bytes(&resp_enc, s->auth_data, ad_len) ||
           !fido2_cbor_encode_uint(&resp_enc, 0x03) || !fido2_cbor_encode_map(&resp_enc, 0)) {
            status = FIDO2_ERR_OTHER;
            goto cleanup;
        }
    }

    if(s->rk) {
        if(!passkey_store_delete_resident_for_user(
               &engine->store, engine->store_dir, s->rp_id, s->user_id, s->user_id_len)) {
            status = FIDO2_ERR_OTHER;
            goto cleanup;
        }
    }

    if(!passkey_store_add(&engine->store, engine->store_dir, &s->record)) {
        status = FIDO2_ERR_OTHER;
        goto cleanup;
    }

    *out_len = fido2_cbor_encoder_size(&resp_enc);
    if(engine->notify_success_fn) engine->notify_success_fn(engine->cb_context);
    status = FIDO2_OK;

cleanup:
    fido2_crypto_secure_zero(s, sizeof(*s));
    free(s);
    return status;
}

/* ---- getAssertion (0x02) & getNextAssertion (0x08) ---- */
static uint8_t fido2_encode_assertion_response(
    const uint8_t rp_hash[32],
    const uint8_t* cred_id,
    size_t cred_id_len,
    const uint8_t priv_key[FIDO2_PRIVATE_KEY_LEN],
    const uint8_t client_data_hash[FIDO2_CLIENT_DATA_HASH_LEN],
    bool up,
    bool uv_verified,
    uint32_t sign_count,
    const Fido2CredentialRecord* opt_record,
    size_t num_creds,
    const uint8_t* hmac_ext_bytes,
    size_t hmac_ext_len,
    uint8_t* out,
    size_t cap,
    size_t* out_len) {
    uint8_t auth_data[160];
    size_t ad_len = 0;
    memcpy(auth_data + ad_len, rp_hash, 32);
    ad_len += 32;
    uint8_t flags = (up ? 0x01 : 0x00) | (uv_verified ? 0x04 : 0x00) |
                    (hmac_ext_len > 0 ? 0x80 : 0x00);
    auth_data[ad_len++] = flags;
    fido2_write_be32(auth_data + ad_len, sign_count);
    ad_len += 4;
    if(hmac_ext_len > 0) {
        if(ad_len + hmac_ext_len > sizeof(auth_data)) return FIDO2_ERR_OTHER;
        memcpy(auth_data + ad_len, hmac_ext_bytes, hmac_ext_len);
        ad_len += hmac_ext_len;
    }

    uint8_t sig[72];
    size_t sig_len = 0;
    if(!fido2_crypto_p256_sign_parts_der(
           priv_key,
           auth_data,
           ad_len,
           client_data_hash,
           FIDO2_CLIENT_DATA_HASH_LEN,
           sig,
           sizeof(sig),
           &sig_len)) {
        return FIDO2_ERR_OTHER;
    }

    bool include_user = (opt_record != NULL && opt_record->resident_key);
    size_t pairs = 3U + (include_user ? 1U : 0U) + (num_creds > 1 ? 1U : 0U);
    Fido2CborEncoder enc;
    if(!fido2_cbor_encoder_init(&enc, out, cap) || !fido2_cbor_encode_map(&enc, pairs)) {
        return FIDO2_ERR_OTHER;
    }

    /* 0x01: credential */
    if(!fido2_cbor_encode_uint(&enc, 0x01) || !fido2_cbor_encode_map(&enc, 2) ||
       !fido2_cbor_encode_text(&enc, "id") ||
       !fido2_cbor_encode_bytes(&enc, cred_id, cred_id_len) ||
       !fido2_cbor_encode_text(&enc, "type") || !fido2_cbor_encode_text(&enc, "public-key")) {
        return FIDO2_ERR_OTHER;
    }

    /* 0x02: authData */
    if(!fido2_cbor_encode_uint(&enc, 0x02) || !fido2_cbor_encode_bytes(&enc, auth_data, ad_len)) {
        return FIDO2_ERR_OTHER;
    }

    /* 0x03: signature */
    if(!fido2_cbor_encode_uint(&enc, 0x03) || !fido2_cbor_encode_bytes(&enc, sig, sig_len)) {
        return FIDO2_ERR_OTHER;
    }

    /* 0x04: user (for resident keys) */
    if(include_user) {
        size_t upairs = 1U + (opt_record->user_name[0] ? 1U : 0U) +
                        (opt_record->user_display_name[0] ? 1U : 0U);
        if(!fido2_cbor_encode_uint(&enc, 0x04) || !fido2_cbor_encode_map(&enc, upairs) ||
           !fido2_cbor_encode_text(&enc, "id") ||
           !fido2_cbor_encode_bytes(&enc, opt_record->user_id, opt_record->user_id_len)) {
            return FIDO2_ERR_OTHER;
        }
        if(opt_record->user_name[0]) {
            if(!fido2_cbor_encode_text(&enc, "name") ||
               !fido2_cbor_encode_text(&enc, opt_record->user_name))
                return FIDO2_ERR_OTHER;
        }
        if(opt_record->user_display_name[0]) {
            if(!fido2_cbor_encode_text(&enc, "displayName") ||
               !fido2_cbor_encode_text(&enc, opt_record->user_display_name))
                return FIDO2_ERR_OTHER;
        }
    }

    /* 0x05: numberOfCredentials */
    if(num_creds > 1) {
        if(!fido2_cbor_encode_uint(&enc, 0x05) || !fido2_cbor_encode_uint(&enc, num_creds)) {
            return FIDO2_ERR_OTHER;
        }
    }

    *out_len = fido2_cbor_encoder_size(&enc);
    return FIDO2_OK;
}

typedef struct {
    char rp_id[FIDO2_MAX_RP_ID_LEN];
    uint8_t client_data_hash[FIDO2_CLIENT_DATA_HASH_LEN];
    bool has_client_data_hash;
    Fido2CredentialDescriptor allow[FIDO2_MAX_ALLOW_LIST];
    size_t allow_count;
    bool has_allow;
    bool has_up;
    bool up;
    bool has_uv;
    bool uv;
    const uint8_t* pin_auth;
    size_t pin_auth_len;
    bool has_pin_auth;
    uint64_t pin_protocol;
    bool has_pin_protocol;

    bool has_appid;
    char appid[FIDO2_MAX_RP_ID_LEN];

    bool has_hmac_secret;
    uint64_t hmac_proto;
    uint8_t hmac_peer_x[FIDO2_PUBLIC_KEY_LEN];
    uint8_t hmac_peer_y[FIDO2_PUBLIC_KEY_LEN];
    uint8_t hmac_salt_enc[FIDO2_HMAC_ENC_MAX_LEN];
    size_t hmac_salt_enc_len;
    uint8_t hmac_salt_auth[FIDO2_HMAC_SECRET_LEN];
    size_t hmac_salt_auth_len;

    uint16_t matched_indices[FIDO2_MAX_CREDENTIALS];
    Fido2CredentialRecord record;
} GetAssertScratch;

static uint8_t fido2_compute_hmac_secret_ext(
    const Fido2Engine* engine,
    const GetAssertScratch* s,
    const Fido2CredentialRecord* rec,
    bool uv_verified,
    uint8_t* ext_out,
    size_t ext_cap,
    size_t* ext_len) {
    *ext_len = 0;
    if(!s->has_hmac_secret || !rec->hmac_secret) return FIDO2_OK;
    if(!s->up && !uv_verified) return FIDO2_ERR_OPERATION_DENIED;

    uint8_t aes_key[32], hmac_key[32];
    if(!fido2_pin_derive_protocol_keys(
           &engine->pin, s->hmac_proto, s->hmac_peer_x, s->hmac_peer_y, aes_key, hmac_key)) {
        return FIDO2_ERR_INVALID_PARAMETER;
    }

    size_t expected_auth = (s->hmac_proto == FIDO2_PIN_PROTOCOL_V1) ? 16U : 32U;
    uint8_t mac[32];
    bool mac_ok =
        s->hmac_salt_auth_len == expected_auth &&
        fido2_crypto_hmac_sha256(hmac_key, 32, s->hmac_salt_enc, s->hmac_salt_enc_len, mac) &&
        fido2_crypto_constant_time_equal(mac, s->hmac_salt_auth, expected_auth);
    fido2_crypto_secure_zero(mac, sizeof(mac));
    fido2_crypto_secure_zero(hmac_key, sizeof(hmac_key));
    if(!mac_ok) {
        fido2_crypto_secure_zero(aes_key, sizeof(aes_key));
        return FIDO2_ERR_PIN_AUTH_INVALID;
    }

    bool valid_enc_len = (s->hmac_proto == FIDO2_PIN_PROTOCOL_V1) ?
                             (s->hmac_salt_enc_len == 32U || s->hmac_salt_enc_len == 64U) :
                             (s->hmac_salt_enc_len == 48U || s->hmac_salt_enc_len == 80U);
    if(!valid_enc_len) {
        fido2_crypto_secure_zero(aes_key, sizeof(aes_key));
        return FIDO2_ERR_INVALID_LENGTH;
    }

    uint8_t plain_salts[FIDO2_HMAC_SALT_MAX_LEN];
    size_t plain_len = 0;
    if(!fido2_pin_decrypt_with_protocol(
           s->hmac_proto,
           aes_key,
           s->hmac_salt_enc,
           s->hmac_salt_enc_len,
           plain_salts,
           sizeof(plain_salts),
           &plain_len) ||
       (plain_len != 32U && plain_len != 64U)) {
        fido2_crypto_secure_zero(aes_key, sizeof(aes_key));
        fido2_crypto_secure_zero(plain_salts, sizeof(plain_salts));
        return FIDO2_ERR_INVALID_LENGTH;
    }

    const uint8_t* secret = uv_verified ? rec->hmac_secret_with_uv : rec->hmac_secret_without_uv;
    uint8_t out_plain[64];
    for(size_t off = 0; off < plain_len; off += 32U) {
        fido2_crypto_hmac_sha256(
            secret, FIDO2_HMAC_SECRET_LEN, plain_salts + off, 32U, out_plain + off);
    }
    fido2_crypto_secure_zero(plain_salts, sizeof(plain_salts));

    uint8_t out_enc[FIDO2_HMAC_OUTPUT_MAX_LEN];
    size_t out_enc_len = 0;
    bool enc_ok = fido2_pin_encrypt_with_protocol(
        s->hmac_proto, aes_key, out_plain, plain_len, out_enc, sizeof(out_enc), &out_enc_len);
    fido2_crypto_secure_zero(aes_key, sizeof(aes_key));
    fido2_crypto_secure_zero(out_plain, sizeof(out_plain));
    if(!enc_ok) return FIDO2_ERR_OTHER;

    Fido2CborEncoder enc;
    if(!fido2_cbor_encoder_init(&enc, ext_out, ext_cap) || !fido2_cbor_encode_map(&enc, 1) ||
       !fido2_cbor_encode_text(&enc, "hmac-secret") ||
       !fido2_cbor_encode_bytes(&enc, out_enc, out_enc_len)) {
        return FIDO2_ERR_OTHER;
    }
    *ext_len = fido2_cbor_encoder_size(&enc);
    return FIDO2_OK;
}

static uint8_t fido2_handle_get_assertion(
    Fido2Engine* engine,
    const uint8_t* req,
    size_t req_len,
    uint8_t* out,
    size_t cap,
    size_t* out_len) {
    GetAssertScratch* s = malloc(sizeof(GetAssertScratch));
    if(!s) return FIDO2_ERR_OTHER;
    memset(s, 0, sizeof(*s));
    s->up = true;

    uint8_t status = FIDO2_ERR_OTHER;
    Fido2CborCursor cur;
    fido2_cbor_cursor_init(&cur, req, req_len);
    size_t pairs = 0;
    if(!fido2_cbor_read_map_start(&cur, &pairs)) {
        status = FIDO2_ERR_INVALID_CBOR;
        goto cleanup;
    }

    for(size_t i = 0; i < pairs; i++) {
        uint64_t key = 0;
        if(!fido2_cbor_read_uint(&cur, &key)) {
            status = FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
            goto cleanup;
        }
        switch(key) {
        case 0x01: {
            const uint8_t* p = NULL;
            size_t n = 0;
            if(!fido2_cbor_read_text_ptr(&cur, &p, &n)) {
                status = FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
                goto cleanup;
            }
            if(n == 0 || n >= sizeof(s->rp_id)) {
                status = FIDO2_ERR_INVALID_PARAMETER;
                goto cleanup;
            }
            memcpy(s->rp_id, p, n);
            s->rp_id[n] = '\0';
            break;
        }
        case 0x02: {
            const uint8_t* p = NULL;
            size_t n = 0;
            if(!fido2_cbor_read_bytes_ptr(&cur, &p, &n)) {
                status = FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
                goto cleanup;
            }
            if(n != FIDO2_CLIENT_DATA_HASH_LEN) {
                status = FIDO2_ERR_INVALID_PARAMETER;
                goto cleanup;
            }
            memcpy(s->client_data_hash, p, n);
            s->has_client_data_hash = true;
            break;
        }
        case 0x03:
            s->has_allow = true;
            status =
                fido2_parse_descriptor_list(&cur, s->allow, FIDO2_MAX_ALLOW_LIST, &s->allow_count);
            if(status != FIDO2_OK) goto cleanup;
            break;
        case 0x04: {
            size_t ep = 0;
            if(!fido2_cbor_read_map_start(&cur, &ep)) {
                status = FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
                goto cleanup;
            }
            for(size_t j = 0; j < ep; j++) {
                const uint8_t* k = NULL;
                size_t kl = 0;
                if(!fido2_cbor_read_text_ptr(&cur, &k, &kl)) {
                    status = FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
                    goto cleanup;
                }
                if(kl == 5 && memcmp(k, "appid", 5) == 0) {
                    const uint8_t* v = NULL;
                    size_t vl = 0;
                    if(!fido2_cbor_read_text_ptr(&cur, &v, &vl)) {
                        status = FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
                        goto cleanup;
                    }
                    if(vl > 0 && vl < sizeof(s->appid)) {
                        memcpy(s->appid, v, vl);
                        s->appid[vl] = '\0';
                        s->has_appid = true;
                    }
                } else if(kl == 11 && memcmp(k, "hmac-secret", 11) == 0) {
                    size_t hp = 0;
                    if(!fido2_cbor_read_map_start(&cur, &hp)) {
                        status = FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
                        goto cleanup;
                    }
                    s->has_hmac_secret = true;
                    s->hmac_proto = FIDO2_PIN_PROTOCOL_V1;
                    for(size_t m = 0; m < hp; m++) {
                        uint64_t hk = 0;
                        if(!fido2_cbor_read_uint(&cur, &hk)) {
                            status = FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
                            goto cleanup;
                        }
                        if(hk == 0x01) {
                            if(!fido2_parse_cose_key_xy(&cur, s->hmac_peer_x, s->hmac_peer_y)) {
                                status = FIDO2_ERR_INVALID_PARAMETER;
                                goto cleanup;
                            }
                        } else if(hk == 0x02) {
                            const uint8_t* p = NULL;
                            size_t n = 0;
                            if(!fido2_cbor_read_bytes_ptr(&cur, &p, &n) ||
                               n > sizeof(s->hmac_salt_enc)) {
                                status = FIDO2_ERR_INVALID_PARAMETER;
                                goto cleanup;
                            }
                            memcpy(s->hmac_salt_enc, p, n);
                            s->hmac_salt_enc_len = n;
                        } else if(hk == 0x03) {
                            const uint8_t* p = NULL;
                            size_t n = 0;
                            if(!fido2_cbor_read_bytes_ptr(&cur, &p, &n) ||
                               n > sizeof(s->hmac_salt_auth)) {
                                status = FIDO2_ERR_INVALID_PARAMETER;
                                goto cleanup;
                            }
                            memcpy(s->hmac_salt_auth, p, n);
                            s->hmac_salt_auth_len = n;
                        } else if(hk == 0x04) {
                            if(!fido2_cbor_read_uint(&cur, &s->hmac_proto)) {
                                status = FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
                                goto cleanup;
                            }
                        } else {
                            if(!fido2_cbor_skip(&cur)) {
                                status = FIDO2_ERR_INVALID_CBOR;
                                goto cleanup;
                            }
                        }
                    }
                } else {
                    if(!fido2_cbor_skip(&cur)) {
                        status = FIDO2_ERR_INVALID_CBOR;
                        goto cleanup;
                    }
                }
            }
            break;
        }
        case 0x05: {
            size_t op = 0;
            if(!fido2_cbor_read_map_start(&cur, &op)) {
                status = FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
                goto cleanup;
            }
            for(size_t j = 0; j < op; j++) {
                const uint8_t* k = NULL;
                size_t kl = 0;
                if(!fido2_cbor_read_text_ptr(&cur, &k, &kl)) {
                    status = FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
                    goto cleanup;
                }
                if(kl == 2 && memcmp(k, "up", 2) == 0) {
                    if(!fido2_cbor_read_bool(&cur, &s->up)) {
                        status = FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
                        goto cleanup;
                    }
                    s->has_up = true;
                } else if(kl == 2 && memcmp(k, "uv", 2) == 0) {
                    if(!fido2_cbor_read_bool(&cur, &s->uv)) {
                        status = FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
                        goto cleanup;
                    }
                    s->has_uv = true;
                } else {
                    if(!fido2_cbor_skip(&cur)) {
                        status = FIDO2_ERR_INVALID_CBOR;
                        goto cleanup;
                    }
                }
            }
            break;
        }
        case 0x06:
            if(!fido2_cbor_read_bytes_ptr(&cur, &s->pin_auth, &s->pin_auth_len)) {
                status = FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
                goto cleanup;
            }
            s->has_pin_auth = true;
            break;
        case 0x07:
            if(!fido2_cbor_read_uint(&cur, &s->pin_protocol)) {
                status = FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
                goto cleanup;
            }
            s->has_pin_protocol = true;
            break;
        default:
            if(!fido2_cbor_skip(&cur)) {
                status = FIDO2_ERR_INVALID_CBOR;
                goto cleanup;
            }
            break;
        }
    }
    if(cur.ptr != cur.end) {
        status = FIDO2_ERR_INVALID_CBOR;
        goto cleanup;
    }
    if(!s->rp_id[0] || !s->has_client_data_hash) {
        status = FIDO2_ERR_MISSING_PARAMETER;
        goto cleanup;
    }
    bool uv_verified = false;
    bool uv_did_up = false;
    if(s->has_pin_auth && s->pin_auth_len == 0) {
        status = fido2_request_approval(engine, Fido2PromptGetAssertion, s->rp_id, "");
        if(status == FIDO2_OK) {
            status = (fido2_pin_is_set(&engine->pin) || fido2_uv_pin_is_set(&engine->pin)) ?
                         FIDO2_ERR_PIN_INVALID :
                         FIDO2_ERR_PIN_NOT_SET;
        }
        goto cleanup;
    }
    if(s->has_pin_auth) {
        if(!fido2_pin_is_set(&engine->pin) && !fido2_uv_pin_is_set(&engine->pin)) {
            status = FIDO2_ERR_PIN_NOT_SET;
            goto cleanup;
        }
        if(!s->has_pin_protocol) {
            status = FIDO2_ERR_MISSING_PARAMETER;
            goto cleanup;
        }
        status = fido2_pin_verify_auth(
            &engine->pin,
            fido2_now_ms(engine),
            s->pin_protocol,
            s->client_data_hash,
            FIDO2_CLIENT_DATA_HASH_LEN,
            s->pin_auth,
            s->pin_auth_len,
            s->rp_id,
            FIDO2_PIN_PERM_GA);
        if(status != FIDO2_OK) goto cleanup;
        uv_verified = true;
    } else if((s->has_uv && s->uv) || engine->state.always_uv) {
        if(fido2_uv_pin_is_ready(&engine->pin)) {
            status = fido2_engine_uv_prompt_cb(s->rp_id, engine);
            if(status == FIDO2_OK) {
                uv_verified = true;
                uv_did_up = true;
            } else if(status == FIDO2_ERR_UV_BLOCKED && fido2_pin_is_set(&engine->pin)) {
                status = FIDO2_ERR_PIN_REQUIRED;
                goto cleanup;
            } else {
                goto cleanup;
            }
        } else if(fido2_pin_is_set(&engine->pin)) {
            status = FIDO2_ERR_PIN_REQUIRED;
            goto cleanup;
        } else if(s->has_uv && s->uv) {
            status = fido2_uv_pin_is_set(&engine->pin) ? FIDO2_ERR_UV_BLOCKED :
                                                         FIDO2_ERR_UNSUPPORTED_OPTION;
            goto cleanup;
        } else {
            status = FIDO2_ERR_PIN_REQUIRED;
            goto cleanup;
        }
    }

    uint8_t rp_hash[32];
    fido2_crypto_sha256((const uint8_t*)s->rp_id, strlen(s->rp_id), rp_hash);

    size_t match_count = 0;
    if(s->has_allow) {
        for(size_t i = 0; i < s->allow_count && match_count < FIDO2_MAX_CREDENTIALS; i++) {
            if(s->allow[i].truncated) continue;
            size_t idx = 0;
            if(passkey_store_find_by_id(&engine->store, s->allow[i].id, s->allow[i].len, &idx) &&
               memcmp(engine->store.entries[idx].rp_id_hash, rp_hash, 32) == 0) {
                if(engine->store.entries[idx].cred_protect == FIDO2_CRED_PROTECT_UV_REQUIRED &&
                   !uv_verified) {
                    continue;
                }
                s->matched_indices[match_count++] = (uint16_t)idx;
            }
        }
    } else {
        uint16_t candidates[FIDO2_MAX_CREDENTIALS];
        size_t n = passkey_store_find_by_rp_hash(
            &engine->store, rp_hash, candidates, FIDO2_MAX_CREDENTIALS);
        for(size_t i = 0; i < n; i++) {
            const Fido2CredentialIndexEntry* e = &engine->store.entries[candidates[i]];
            if(!e->resident_key) continue;
            if(e->cred_protect >= FIDO2_CRED_PROTECT_UV_OPTIONAL_WITH_CRED_ID && !uv_verified) {
                continue;
            }
            s->matched_indices[match_count++] = candidates[i];
        }
    }

    /* Fallback: check allowList for legacy Flipware U2F key handles (64 or 65 bytes) */
    if(match_count == 0 && s->has_allow && engine->legacy_derive_fn) {
        uint8_t legacy_priv[FIDO2_PRIVATE_KEY_LEN];
        uint8_t used_hash[32];
        const Fido2CredentialDescriptor* matched_desc = NULL;

        uint8_t appid_hash[32];
        if(s->has_appid) {
            fido2_crypto_sha256((const uint8_t*)s->appid, strlen(s->appid), appid_hash);
        }

        for(size_t i = 0; i < s->allow_count; i++) {
            if(s->allow[i].truncated) continue;
            if(s->allow[i].len != FIDO2_LEGACY_HANDLE_MIN_LEN &&
               s->allow[i].len != FIDO2_LEGACY_HANDLE_MAX_LEN) {
                continue;
            }
            if(engine->legacy_derive_fn(
                   s->allow[i].id, s->allow[i].len, rp_hash, legacy_priv, engine->cb_context)) {
                memcpy(used_hash, rp_hash, 32);
                matched_desc = &s->allow[i];
                break;
            }
            if(s->has_appid &&
               engine->legacy_derive_fn(
                   s->allow[i].id, s->allow[i].len, appid_hash, legacy_priv, engine->cb_context)) {
                memcpy(used_hash, appid_hash, 32);
                matched_desc = &s->allow[i];
                break;
            }
        }

        if(matched_desc) {
            if(s->up && !uv_did_up) {
                status = fido2_request_approval(
                    engine, Fido2PromptGetAssertion, s->rp_id, "Legacy U2F key");
                if(status != FIDO2_OK) {
                    fido2_crypto_secure_zero(legacy_priv, sizeof(legacy_priv));
                    goto cleanup;
                }
            }
            uint32_t sign_count = fido2_next_counter(engine);
            if(sign_count == 0) {
                fido2_crypto_secure_zero(legacy_priv, sizeof(legacy_priv));
                status = FIDO2_ERR_OTHER;
                goto cleanup;
            }
            status = fido2_encode_assertion_response(
                used_hash,
                matched_desc->id,
                matched_desc->len,
                legacy_priv,
                s->client_data_hash,
                s->up,
                uv_verified,
                sign_count,
                NULL,
                1,
                NULL,
                0,
                out,
                cap,
                out_len);
            fido2_crypto_secure_zero(legacy_priv, sizeof(legacy_priv));
            if(status == FIDO2_OK && engine->notify_success_fn) {
                engine->notify_success_fn(engine->cb_context);
            }
            goto cleanup;
        }
    }

    if(match_count == 0) {
        status = FIDO2_ERR_NO_CREDENTIALS;
        goto cleanup;
    }

    if(!passkey_store_load_by_index(
           &engine->store, engine->store_dir, s->matched_indices[0], &s->record)) {
        status = FIDO2_ERR_OTHER;
        goto cleanup;
    }

    if(s->up && !uv_did_up) {
        status = fido2_request_approval(
            engine,
            Fido2PromptGetAssertion,
            s->rp_id,
            s->record.user_name[0] ? s->record.user_name : s->record.user_display_name);
        if(status != FIDO2_OK) goto cleanup;
    }

    uint8_t priv_key[FIDO2_PRIVATE_KEY_LEN];
    if(!fido2_crypto_enclave_unseal(
           s->record.private_iv, s->record.private_wrapped, priv_key, sizeof(priv_key))) {
        status = FIDO2_ERR_OTHER;
        goto cleanup;
    }

    uint8_t hmac_ext[100];
    size_t hmac_ext_len = 0;
    status = fido2_compute_hmac_secret_ext(
        engine, s, &s->record, uv_verified, hmac_ext, sizeof(hmac_ext), &hmac_ext_len);
    if(status != FIDO2_OK) {
        fido2_crypto_secure_zero(priv_key, sizeof(priv_key));
        goto cleanup;
    }

    uint32_t sign_count = fido2_next_counter(engine);
    if(sign_count == 0) {
        fido2_crypto_secure_zero(priv_key, sizeof(priv_key));
        status = FIDO2_ERR_OTHER;
        goto cleanup;
    }

    status = fido2_encode_assertion_response(
        rp_hash,
        s->record.credential_id,
        s->record.credential_id_len,
        priv_key,
        s->client_data_hash,
        s->up,
        uv_verified,
        sign_count,
        &s->record,
        match_count,
        hmac_ext,
        hmac_ext_len,
        out,
        cap,
        out_len);
    fido2_crypto_secure_zero(priv_key, sizeof(priv_key));

    if(status == FIDO2_OK) {
        if(match_count > 1) {
            engine->queue_active = true;
            engine->queue_count = (uint8_t)match_count;
            engine->queue_pos = 1;
            engine->queue_expires_ms = fido2_now_ms(engine) + FIDO2_APPROVAL_TIMEOUT_MS;
            engine->queue_uv_verified = uv_verified;
            engine->queue_up = s->up;
            memcpy(
                engine->queue_client_data_hash, s->client_data_hash, FIDO2_CLIENT_DATA_HASH_LEN);
            memcpy(engine->queue_indices, s->matched_indices, match_count * sizeof(uint16_t));
            strncpy(engine->queue_rp_id, s->rp_id, sizeof(engine->queue_rp_id) - 1);
        } else {
            fido2_queue_clear(engine);
        }
        if(engine->notify_success_fn) engine->notify_success_fn(engine->cb_context);
    }

cleanup:
    fido2_crypto_secure_zero(s, sizeof(*s));
    free(s);
    return status;
}

static uint8_t fido2_handle_get_next_assertion(
    Fido2Engine* engine,
    uint8_t* out,
    size_t cap,
    size_t* out_len) {
    if(!engine->queue_active || engine->queue_pos >= engine->queue_count) {
        return FIDO2_ERR_NOT_ALLOWED;
    }
    if((uint32_t)(fido2_now_ms(engine) - engine->queue_expires_ms) < 0x80000000UL &&
       fido2_now_ms(engine) > engine->queue_expires_ms) {
        fido2_queue_clear(engine);
        return FIDO2_ERR_NOT_ALLOWED;
    }

    Fido2CredentialRecord* rec = malloc(sizeof(Fido2CredentialRecord));
    if(!rec) return FIDO2_ERR_OTHER;

    uint16_t idx = engine->queue_indices[engine->queue_pos];
    if(!passkey_store_load_by_index(&engine->store, engine->store_dir, idx, rec)) {
        free(rec);
        return FIDO2_ERR_OTHER;
    }

    uint8_t priv_key[FIDO2_PRIVATE_KEY_LEN];
    if(!fido2_crypto_enclave_unseal(
           rec->private_iv, rec->private_wrapped, priv_key, sizeof(priv_key))) {
        fido2_crypto_secure_zero(rec, sizeof(*rec));
        free(rec);
        return FIDO2_ERR_OTHER;
    }

    uint32_t sign_count = fido2_next_counter(engine);
    uint8_t rp_hash[32];
    fido2_crypto_sha256((const uint8_t*)engine->queue_rp_id, strlen(engine->queue_rp_id), rp_hash);

    uint8_t status = FIDO2_ERR_OTHER;
    if(sign_count > 0) {
        status = fido2_encode_assertion_response(
            rp_hash,
            rec->credential_id,
            rec->credential_id_len,
            priv_key,
            engine->queue_client_data_hash,
            engine->queue_up,
            engine->queue_uv_verified,
            sign_count,
            rec,
            1,
            NULL,
            0,
            out,
            cap,
            out_len);
    }

    fido2_crypto_secure_zero(priv_key, sizeof(priv_key));
    fido2_crypto_secure_zero(rec, sizeof(*rec));
    free(rec);

    if(status == FIDO2_OK) {
        engine->queue_pos++;
        if(engine->queue_pos >= engine->queue_count) {
            fido2_queue_clear(engine);
        }
    }
    return status;
}

/* ---- credentialManagement (0x0A) ---- */
static uint8_t fido2_cm_verify_auth(
    const Fido2Engine* engine,
    uint8_t sub,
    const uint8_t* params_raw,
    size_t params_len,
    bool has_pin_proto,
    uint64_t pin_proto,
    bool has_pin_auth,
    const uint8_t* pin_auth,
    size_t pin_auth_len) {
    if(!fido2_pin_is_set(&engine->pin) && !fido2_uv_pin_is_set(&engine->pin)) {
        return FIDO2_ERR_PIN_NOT_SET;
    }
    if(!has_pin_auth) return FIDO2_ERR_PIN_REQUIRED;
    if(!has_pin_proto) return FIDO2_ERR_MISSING_PARAMETER;
    if(1U + params_len > 256U) return FIDO2_ERR_INVALID_LENGTH;

    uint8_t msg[256];
    msg[0] = sub;
    if(params_len > 0) memcpy(msg + 1, params_raw, params_len);
    return fido2_pin_verify_auth(
        &engine->pin,
        fido2_now_ms(engine),
        pin_proto,
        msg,
        1U + params_len,
        pin_auth,
        pin_auth_len,
        NULL,
        FIDO2_PIN_PERM_CM);
}

static uint8_t fido2_cm_parse_cred_id(
    const uint8_t* params_raw,
    size_t params_len,
    uint8_t out_id[FIDO2_LEGACY_HANDLE_MAX_LEN],
    size_t* out_id_len) {
    Fido2CborCursor cur;
    fido2_cbor_cursor_init(&cur, params_raw, params_len);
    size_t pairs = 0;
    if(!fido2_cbor_read_map_start(&cur, &pairs)) return FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
    bool found = false;
    for(size_t i = 0; i < pairs; i++) {
        uint64_t k = 0;
        if(!fido2_cbor_read_uint(&cur, &k)) return FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
        if(k == 0x02) {
            size_t dp = 0;
            if(!fido2_cbor_read_map_start(&cur, &dp)) return FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
            const uint8_t* id_ptr = NULL;
            size_t id_len = 0;
            bool is_pk = false;
            for(size_t j = 0; j < dp; j++) {
                const uint8_t* dk = NULL;
                size_t dkl = 0;
                if(!fido2_cbor_read_text_ptr(&cur, &dk, &dkl))
                    return FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
                if(dkl == 2 && memcmp(dk, "id", 2) == 0) {
                    if(!fido2_cbor_read_bytes_ptr(&cur, &id_ptr, &id_len))
                        return FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
                } else if(dkl == 4 && memcmp(dk, "type", 4) == 0) {
                    const uint8_t* t = NULL;
                    size_t tl = 0;
                    if(!fido2_cbor_read_text_ptr(&cur, &t, &tl))
                        return FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
                    is_pk = (tl == 10 && memcmp(t, "public-key", 10) == 0);
                } else {
                    if(!fido2_cbor_skip(&cur)) return FIDO2_ERR_INVALID_CBOR;
                }
            }
            if(!id_ptr || !is_pk || id_len == 0 || id_len > FIDO2_LEGACY_HANDLE_MAX_LEN) {
                return FIDO2_ERR_INVALID_PARAMETER;
            }
            memcpy(out_id, id_ptr, id_len);
            *out_id_len = id_len;
            found = true;
        } else {
            if(!fido2_cbor_skip(&cur)) return FIDO2_ERR_INVALID_CBOR;
        }
    }
    return found ? FIDO2_OK : FIDO2_ERR_MISSING_PARAMETER;
}

static uint8_t fido2_cm_encode_cred_entry(
    const Fido2CredentialRecord* rec,
    bool include_total,
    size_t total_creds,
    uint8_t* out,
    size_t cap,
    size_t* out_len) {
    Fido2CborEncoder enc;
    if(!fido2_cbor_encoder_init(&enc, out, cap)) return FIDO2_ERR_OTHER;
    size_t pairs = include_total ? 5U : 4U;
    if(!fido2_cbor_encode_map(&enc, pairs)) return FIDO2_ERR_OTHER;

    /* 0x06: user */
    size_t upairs = 1U + (rec->user_name[0] ? 1U : 0U) + (rec->user_display_name[0] ? 1U : 0U);
    if(!fido2_cbor_encode_uint(&enc, 0x06) || !fido2_cbor_encode_map(&enc, upairs) ||
       !fido2_cbor_encode_text(&enc, "id") ||
       !fido2_cbor_encode_bytes(&enc, rec->user_id, rec->user_id_len)) {
        return FIDO2_ERR_OTHER;
    }
    if(rec->user_name[0]) {
        if(!fido2_cbor_encode_text(&enc, "name") ||
           !fido2_cbor_encode_text(&enc, rec->user_name)) {
            return FIDO2_ERR_OTHER;
        }
    }
    if(rec->user_display_name[0]) {
        if(!fido2_cbor_encode_text(&enc, "displayName") ||
           !fido2_cbor_encode_text(&enc, rec->user_display_name)) {
            return FIDO2_ERR_OTHER;
        }
    }

    /* 0x07: credentialID */
    if(!fido2_cbor_encode_uint(&enc, 0x07) || !fido2_cbor_encode_map(&enc, 2) ||
       !fido2_cbor_encode_text(&enc, "id") ||
       !fido2_cbor_encode_bytes(&enc, rec->credential_id, rec->credential_id_len) ||
       !fido2_cbor_encode_text(&enc, "type") || !fido2_cbor_encode_text(&enc, "public-key")) {
        return FIDO2_ERR_OTHER;
    }

    /* 0x08: publicKey */
    if(!fido2_cbor_encode_uint(&enc, 0x08) ||
       !fido2_cbor_encode_p256_cose_key(
           &enc, -7, rec->public_x, FIDO2_PUBLIC_KEY_LEN, rec->public_y, FIDO2_PUBLIC_KEY_LEN)) {
        return FIDO2_ERR_OTHER;
    }

    /* 0x09: totalCredentials */
    if(include_total) {
        if(!fido2_cbor_encode_uint(&enc, 0x09) || !fido2_cbor_encode_uint(&enc, total_creds)) {
            return FIDO2_ERR_OTHER;
        }
    }

    /* 0x0A: credProtect */
    if(!fido2_cbor_encode_uint(&enc, 0x0A) || !fido2_cbor_encode_uint(&enc, rec->cred_protect)) {
        return FIDO2_ERR_OTHER;
    }

    *out_len = fido2_cbor_encoder_size(&enc);
    return FIDO2_OK;
}

static uint8_t fido2_handle_cred_mgmt(
    Fido2Engine* engine,
    const uint8_t* req,
    size_t req_len,
    uint8_t* out,
    size_t cap,
    size_t* out_len) {
    Fido2CborCursor cur;
    fido2_cbor_cursor_init(&cur, req, req_len);
    size_t pairs = 0;
    if(!fido2_cbor_read_map_start(&cur, &pairs)) return FIDO2_ERR_INVALID_CBOR;

    bool has_sub = false;
    uint64_t sub = 0;
    const uint8_t* params_raw = NULL;
    size_t params_len = 0;
    bool has_pin_proto = false;
    uint64_t pin_proto = 0;
    bool has_pin_auth = false;
    const uint8_t* pin_auth = NULL;
    size_t pin_auth_len = 0;

    for(size_t i = 0; i < pairs; i++) {
        uint64_t key = 0;
        if(!fido2_cbor_read_uint(&cur, &key)) return FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
        switch(key) {
        case 0x01:
            if(!fido2_cbor_read_uint(&cur, &sub)) return FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
            has_sub = true;
            break;
        case 0x02:
            params_raw = cur.ptr;
            if(!fido2_cbor_skip(&cur)) return FIDO2_ERR_INVALID_CBOR;
            params_len = (size_t)(cur.ptr - params_raw);
            break;
        case 0x03:
            if(!fido2_cbor_read_uint(&cur, &pin_proto)) return FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
            has_pin_proto = true;
            break;
        case 0x04:
            if(!fido2_cbor_read_bytes_ptr(&cur, &pin_auth, &pin_auth_len))
                return FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
            has_pin_auth = true;
            break;
        default:
            if(!fido2_cbor_skip(&cur)) return FIDO2_ERR_INVALID_CBOR;
            break;
        }
    }
    if(cur.ptr != cur.end) return FIDO2_ERR_INVALID_CBOR;
    if(!has_sub) return FIDO2_ERR_MISSING_PARAMETER;

    switch(sub) {
    case 0x01: { /* getCredsMetadata */
        uint8_t st = fido2_cm_verify_auth(
            engine, 0x01, NULL, 0, has_pin_proto, pin_proto, has_pin_auth, pin_auth, pin_auth_len);
        if(st != FIDO2_OK) return st;

        size_t rk_count = 0;
        for(size_t i = 0; i < engine->store.count; i++) {
            if(engine->store.entries[i].in_use && engine->store.entries[i].resident_key) {
                rk_count++;
            }
        }
        size_t remaining = (engine->store.count < FIDO2_MAX_CREDENTIALS) ?
                               (FIDO2_MAX_CREDENTIALS - engine->store.count) :
                               0U;
        Fido2CborEncoder enc;
        if(!fido2_cbor_encoder_init(&enc, out, cap) || !fido2_cbor_encode_map(&enc, 2) ||
           !fido2_cbor_encode_uint(&enc, 0x01) || !fido2_cbor_encode_uint(&enc, rk_count) ||
           !fido2_cbor_encode_uint(&enc, 0x02) || !fido2_cbor_encode_uint(&enc, remaining)) {
            return FIDO2_ERR_OTHER;
        }
        *out_len = fido2_cbor_encoder_size(&enc);
        return FIDO2_OK;
    }
    case 0x02: { /* enumerateRPsBegin */
        uint8_t st = fido2_cm_verify_auth(
            engine, 0x02, NULL, 0, has_pin_proto, pin_proto, has_pin_auth, pin_auth, pin_auth_len);
        if(st != FIDO2_OK) return st;

        engine->cm_rp_active = false;
        engine->cm_rp_count = 0;
        engine->cm_rp_pos = 0;
        for(size_t i = 0; i < engine->store.count; i++) {
            const Fido2CredentialIndexEntry* e = &engine->store.entries[i];
            if(!e->in_use || !e->resident_key) continue;
            bool dup = false;
            for(size_t j = 0; j < engine->cm_rp_count; j++) {
                if(memcmp(
                       engine->store.entries[engine->cm_rp_indices[j]].rp_id_hash,
                       e->rp_id_hash,
                       32) == 0) {
                    dup = true;
                    break;
                }
            }
            if(!dup) {
                engine->cm_rp_indices[engine->cm_rp_count++] = (uint16_t)i;
            }
        }
        if(engine->cm_rp_count == 0) return FIDO2_ERR_NO_CREDENTIALS;

        const Fido2CredentialIndexEntry* first = &engine->store.entries[engine->cm_rp_indices[0]];
        Fido2CborEncoder enc;
        if(!fido2_cbor_encoder_init(&enc, out, cap) || !fido2_cbor_encode_map(&enc, 3) ||
           !fido2_cbor_encode_uint(&enc, 0x03) || !fido2_cbor_encode_map(&enc, 1) ||
           !fido2_cbor_encode_text(&enc, "id") || !fido2_cbor_encode_text(&enc, first->rp_id) ||
           !fido2_cbor_encode_uint(&enc, 0x04) ||
           !fido2_cbor_encode_bytes(&enc, first->rp_id_hash, 32) ||
           !fido2_cbor_encode_uint(&enc, 0x05) ||
           !fido2_cbor_encode_uint(&enc, engine->cm_rp_count)) {
            return FIDO2_ERR_OTHER;
        }
        engine->cm_rp_active = true;
        engine->cm_rp_pos = 1;
        *out_len = fido2_cbor_encoder_size(&enc);
        return FIDO2_OK;
    }
    case 0x03: { /* enumerateRPsGetNextRP */
        if(!engine->cm_rp_active || engine->cm_rp_pos >= engine->cm_rp_count) {
            engine->cm_rp_active = false;
            return FIDO2_ERR_NO_CREDENTIALS;
        }
        const Fido2CredentialIndexEntry* entry =
            &engine->store.entries[engine->cm_rp_indices[engine->cm_rp_pos]];
        Fido2CborEncoder enc;
        if(!fido2_cbor_encoder_init(&enc, out, cap) || !fido2_cbor_encode_map(&enc, 2) ||
           !fido2_cbor_encode_uint(&enc, 0x03) || !fido2_cbor_encode_map(&enc, 1) ||
           !fido2_cbor_encode_text(&enc, "id") || !fido2_cbor_encode_text(&enc, entry->rp_id) ||
           !fido2_cbor_encode_uint(&enc, 0x04) ||
           !fido2_cbor_encode_bytes(&enc, entry->rp_id_hash, 32)) {
            return FIDO2_ERR_OTHER;
        }
        engine->cm_rp_pos++;
        if(engine->cm_rp_pos >= engine->cm_rp_count) engine->cm_rp_active = false;
        *out_len = fido2_cbor_encoder_size(&enc);
        return FIDO2_OK;
    }
    case 0x04: { /* enumerateCredentialsBegin */
        if(!params_raw) return FIDO2_ERR_MISSING_PARAMETER;
        uint8_t st = fido2_cm_verify_auth(
            engine,
            0x04,
            params_raw,
            params_len,
            has_pin_proto,
            pin_proto,
            has_pin_auth,
            pin_auth,
            pin_auth_len);
        if(st != FIDO2_OK) return st;

        Fido2CborCursor pcur;
        fido2_cbor_cursor_init(&pcur, params_raw, params_len);
        size_t pp = 0;
        if(!fido2_cbor_read_map_start(&pcur, &pp)) return FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
        const uint8_t* rp_hash = NULL;
        size_t rp_hash_len = 0;
        for(size_t i = 0; i < pp; i++) {
            uint64_t pk = 0;
            if(!fido2_cbor_read_uint(&pcur, &pk)) return FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
            if(pk == 0x01) {
                if(!fido2_cbor_read_bytes_ptr(&pcur, &rp_hash, &rp_hash_len))
                    return FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
            } else {
                if(!fido2_cbor_skip(&pcur)) return FIDO2_ERR_INVALID_CBOR;
            }
        }
        if(!rp_hash || rp_hash_len != 32) return FIDO2_ERR_INVALID_PARAMETER;

        engine->cm_cred_active = false;
        engine->cm_cred_count = 0;
        engine->cm_cred_pos = 0;
        for(size_t i = 0; i < engine->store.count; i++) {
            const Fido2CredentialIndexEntry* e = &engine->store.entries[i];
            if(e->in_use && e->resident_key && memcmp(e->rp_id_hash, rp_hash, 32) == 0) {
                engine->cm_cred_indices[engine->cm_cred_count++] = (uint16_t)i;
            }
        }
        if(engine->cm_cred_count == 0) return FIDO2_ERR_NO_CREDENTIALS;

        Fido2CredentialRecord* rec = malloc(sizeof(Fido2CredentialRecord));
        if(!rec) return FIDO2_ERR_OTHER;
        uint8_t enc_st = FIDO2_ERR_OTHER;
        if(passkey_store_load_by_index(
               &engine->store, engine->store_dir, engine->cm_cred_indices[0], rec)) {
            enc_st =
                fido2_cm_encode_cred_entry(rec, true, engine->cm_cred_count, out, cap, out_len);
        }
        fido2_crypto_secure_zero(rec, sizeof(*rec));
        free(rec);
        if(enc_st == FIDO2_OK) {
            engine->cm_cred_active = true;
            engine->cm_cred_pos = 1;
        }
        return enc_st;
    }
    case 0x05: { /* enumerateCredentialsGetNextCredential */
        if(!engine->cm_cred_active || engine->cm_cred_pos >= engine->cm_cred_count) {
            engine->cm_cred_active = false;
            return FIDO2_ERR_NO_CREDENTIALS;
        }
        Fido2CredentialRecord* rec = malloc(sizeof(Fido2CredentialRecord));
        if(!rec) return FIDO2_ERR_OTHER;
        uint8_t enc_st = FIDO2_ERR_OTHER;
        if(passkey_store_load_by_index(
               &engine->store,
               engine->store_dir,
               engine->cm_cred_indices[engine->cm_cred_pos],
               rec)) {
            enc_st = fido2_cm_encode_cred_entry(rec, false, 0, out, cap, out_len);
        }
        fido2_crypto_secure_zero(rec, sizeof(*rec));
        free(rec);
        if(enc_st == FIDO2_OK) {
            engine->cm_cred_pos++;
            if(engine->cm_cred_pos >= engine->cm_cred_count) engine->cm_cred_active = false;
        }
        return enc_st;
    }
    case 0x06: { /* deleteCredential */
        if(!params_raw) return FIDO2_ERR_MISSING_PARAMETER;
        uint8_t st = fido2_cm_verify_auth(
            engine,
            0x06,
            params_raw,
            params_len,
            has_pin_proto,
            pin_proto,
            has_pin_auth,
            pin_auth,
            pin_auth_len);
        if(st != FIDO2_OK) return st;

        uint8_t cred_id[FIDO2_LEGACY_HANDLE_MAX_LEN];
        size_t cred_id_len = 0;
        st = fido2_cm_parse_cred_id(params_raw, params_len, cred_id, &cred_id_len);
        if(st != FIDO2_OK) return st;

        size_t idx = 0;
        if(!passkey_store_find_by_id(&engine->store, cred_id, cred_id_len, &idx)) {
            return FIDO2_ERR_NO_CREDENTIALS;
        }
        fido2_cm_clear(engine);
        return passkey_store_delete_by_index(&engine->store, engine->store_dir, idx) ?
                   FIDO2_OK :
                   FIDO2_ERR_OTHER;
    }
    case 0x07: { /* updateUserInformation */
        if(!params_raw) return FIDO2_ERR_MISSING_PARAMETER;
        uint8_t st = fido2_cm_verify_auth(
            engine,
            0x07,
            params_raw,
            params_len,
            has_pin_proto,
            pin_proto,
            has_pin_auth,
            pin_auth,
            pin_auth_len);
        if(st != FIDO2_OK) return st;

        uint8_t cred_id[FIDO2_LEGACY_HANDLE_MAX_LEN];
        size_t cred_id_len = 0;
        st = fido2_cm_parse_cred_id(params_raw, params_len, cred_id, &cred_id_len);
        if(st != FIDO2_OK) return st;

        Fido2CborCursor pcur;
        fido2_cbor_cursor_init(&pcur, params_raw, params_len);
        size_t pp = 0;
        if(!fido2_cbor_read_map_start(&pcur, &pp)) return FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
        bool has_user = false;
        uint8_t user_id[FIDO2_MAX_USER_ID_LEN] = {0};
        size_t user_id_len = 0;
        bool has_user_id = false;
        char user_name[FIDO2_MAX_USER_NAME_LEN] = {0};
        char user_disp[FIDO2_MAX_DISPLAY_NAME_LEN] = {0};

        for(size_t i = 0; i < pp; i++) {
            uint64_t pk = 0;
            if(!fido2_cbor_read_uint(&pcur, &pk)) return FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
            if(pk == 0x03) {
                size_t up = 0;
                if(!fido2_cbor_read_map_start(&pcur, &up)) return FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
                has_user = true;
                for(size_t j = 0; j < up; j++) {
                    const uint8_t* uk = NULL;
                    size_t ukl = 0;
                    if(!fido2_cbor_read_text_ptr(&pcur, &uk, &ukl))
                        return FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
                    if(ukl == 2 && memcmp(uk, "id", 2) == 0) {
                        const uint8_t* v = NULL;
                        size_t vl = 0;
                        if(!fido2_cbor_read_bytes_ptr(&pcur, &v, &vl) || vl > sizeof(user_id)) {
                            return FIDO2_ERR_INVALID_PARAMETER;
                        }
                        if(vl > 0) memcpy(user_id, v, vl);
                        user_id_len = vl;
                        has_user_id = true;
                    } else if(ukl == 4 && memcmp(uk, "name", 4) == 0) {
                        const uint8_t* v = NULL;
                        size_t vl = 0;
                        if(!fido2_cbor_read_text_ptr(&pcur, &v, &vl))
                            return FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
                        size_t copy = vl < sizeof(user_name) - 1 ? vl : sizeof(user_name) - 1;
                        if(copy > 0) memcpy(user_name, v, copy);
                        user_name[copy] = '\0';
                    } else if(ukl == 11 && memcmp(uk, "displayName", 11) == 0) {
                        const uint8_t* v = NULL;
                        size_t vl = 0;
                        if(!fido2_cbor_read_text_ptr(&pcur, &v, &vl))
                            return FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
                        size_t copy = vl < sizeof(user_disp) - 1 ? vl : sizeof(user_disp) - 1;
                        if(copy > 0) memcpy(user_disp, v, copy);
                        user_disp[copy] = '\0';
                    } else {
                        if(!fido2_cbor_skip(&pcur)) return FIDO2_ERR_INVALID_CBOR;
                    }
                }
            } else {
                if(!fido2_cbor_skip(&pcur)) return FIDO2_ERR_INVALID_CBOR;
            }
        }
        if(!has_user || !has_user_id) return FIDO2_ERR_MISSING_PARAMETER;

        size_t idx = 0;
        if(!passkey_store_find_by_id(&engine->store, cred_id, cred_id_len, &idx)) {
            return FIDO2_ERR_NO_CREDENTIALS;
        }
        return passkey_store_update_user_info(
                   &engine->store,
                   engine->store_dir,
                   idx,
                   user_id,
                   user_id_len,
                   user_name,
                   user_disp) ?
                   FIDO2_OK :
                   FIDO2_ERR_OTHER;
    }
    default:
        return FIDO2_ERR_INVALID_SUBCOMMAND;
    }
}

/* ---- authenticatorConfig (0x0D) ---- */
static uint8_t fido2_handle_config(Fido2Engine* engine, const uint8_t* req, size_t req_len) {
    Fido2CborCursor cur;
    fido2_cbor_cursor_init(&cur, req, req_len);
    size_t pairs = 0;
    if(!fido2_cbor_read_map_start(&cur, &pairs)) return FIDO2_ERR_INVALID_CBOR;

    bool has_sub = false;
    uint64_t sub = 0;
    const uint8_t* params_raw = NULL;
    size_t params_len = 0;
    bool has_pin_proto = false;
    uint64_t pin_proto = 0;
    bool has_pin_auth = false;
    const uint8_t* pin_auth = NULL;
    size_t pin_auth_len = 0;

    for(size_t i = 0; i < pairs; i++) {
        uint64_t key = 0;
        if(!fido2_cbor_read_uint(&cur, &key)) return FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
        switch(key) {
        case 0x01:
            if(!fido2_cbor_read_uint(&cur, &sub)) return FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
            has_sub = true;
            break;
        case 0x02:
            params_raw = cur.ptr;
            if(!fido2_cbor_skip(&cur)) return FIDO2_ERR_INVALID_CBOR;
            params_len = (size_t)(cur.ptr - params_raw);
            break;
        case 0x03:
            if(!fido2_cbor_read_uint(&cur, &pin_proto)) return FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
            has_pin_proto = true;
            break;
        case 0x04:
            if(!fido2_cbor_read_bytes_ptr(&cur, &pin_auth, &pin_auth_len))
                return FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
            has_pin_auth = true;
            break;
        default:
            if(!fido2_cbor_skip(&cur)) return FIDO2_ERR_INVALID_CBOR;
            break;
        }
    }
    if(cur.ptr != cur.end) return FIDO2_ERR_INVALID_CBOR;
    if(!has_sub) return FIDO2_ERR_MISSING_PARAMETER;

    if(!fido2_pin_is_set(&engine->pin) && !fido2_uv_pin_is_set(&engine->pin)) {
        return FIDO2_ERR_PIN_NOT_SET;
    }
    if(!has_pin_auth) return FIDO2_ERR_PIN_REQUIRED;
    if(!has_pin_proto) return FIDO2_ERR_MISSING_PARAMETER;
    if(34U + params_len > 256U) return FIDO2_ERR_INVALID_LENGTH;
    uint8_t msg[256];
    memset(msg, 0xFF, 32);
    msg[32] = Fido2CmdConfig;
    msg[33] = (uint8_t)sub;
    if(params_len > 0) memcpy(msg + 34, params_raw, params_len);
    uint8_t st = fido2_pin_verify_auth(
        &engine->pin,
        fido2_now_ms(engine),
        pin_proto,
        msg,
        34U + params_len,
        pin_auth,
        pin_auth_len,
        NULL,
        FIDO2_PIN_PERM_ACFG);
    if(st != FIDO2_OK) return st;

    switch(sub) {
    case 0x01: /* enableEnterpriseAttestation */
        return FIDO2_ERR_UNSUPPORTED_OPTION;
    case 0x02: /* toggleAlwaysUv */
        return fido2_engine_set_always_uv(engine, !engine->state.always_uv) ? FIDO2_OK :
                                                                              FIDO2_ERR_OTHER;
    case 0x03: { /* setMinPINLength */
        if(!params_raw) return FIDO2_ERR_MISSING_PARAMETER;
        Fido2CborCursor pcur;
        fido2_cbor_cursor_init(&pcur, params_raw, params_len);
        size_t pp = 0;
        if(!fido2_cbor_read_map_start(&pcur, &pp)) return FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
        bool has_min_len = false;
        uint64_t new_min_len = 0;
        for(size_t i = 0; i < pp; i++) {
            uint64_t pk = 0;
            if(!fido2_cbor_read_uint(&pcur, &pk)) return FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
            if(pk == 0x01) {
                if(!fido2_cbor_read_uint(&pcur, &new_min_len))
                    return FIDO2_ERR_CBOR_UNEXPECTED_TYPE;
                has_min_len = true;
            } else {
                if(!fido2_cbor_skip(&pcur)) return FIDO2_ERR_INVALID_CBOR;
            }
        }
        if(!has_min_len) return FIDO2_ERR_MISSING_PARAMETER;
        uint8_t cur_min = fido2_engine_get_min_pin_length(engine);
        if(new_min_len < cur_min || new_min_len > FIDO2_MAX_PIN_LENGTH) {
            return FIDO2_ERR_PIN_POLICY_VIOLATION;
        }
        engine->state.min_pin_length = (uint8_t)new_min_len;
        return passkey_state_save(&engine->state) ? FIDO2_OK : FIDO2_ERR_OTHER;
    }
    default:
        return FIDO2_ERR_INVALID_SUBCOMMAND;
    }
}

static uint8_t fido2_handle_reset(Fido2Engine* engine) {
    uint32_t now = fido2_now_ms(engine);
    if((uint32_t)(now - engine->usb_connect_ms) > FIDO2_RESET_WINDOW_MS) {
        return FIDO2_ERR_NOT_ALLOWED;
    }

    uint8_t status =
        fido2_request_approval(engine, Fido2PromptReset, "Reset Passkeys", "Erase passkeys & PIN");
    if(status != FIDO2_OK) return status;

    fido2_queue_clear(engine);
    if(!fido2_engine_wipe_and_reset(engine)) {
        return FIDO2_ERR_OTHER;
    }
    if(engine->notify_success_fn) engine->notify_success_fn(engine->cb_context);
    return FIDO2_OK;
}

size_t fido2_engine_handle_cbor(
    Fido2Engine* engine,
    const uint8_t* req,
    size_t req_len,
    uint8_t* resp,
    size_t resp_capacity) {
    if(!engine || !req || !resp || resp_capacity < 1) return 0;
    if(req_len == 0) {
        resp[0] = FIDO2_ERR_INVALID_LENGTH;
        return 1;
    }

    uint8_t cmd = req[0];
    const uint8_t* body = req + 1;
    size_t body_len = req_len - 1;
    size_t out_len = 0;
    uint8_t status = FIDO2_ERR_INVALID_COMMAND;

    if(cmd != Fido2CmdGetInfo) {
        if(engine->is_locked_fn && engine->is_locked_fn(engine->cb_context)) {
            if(engine->locked_notify_fn) engine->locked_notify_fn(engine->cb_context);
            resp[0] = FIDO2_ERR_OPERATION_DENIED;
            return 1;
        }
        if(engine->state.rollback_detected && cmd != Fido2CmdReset) {
            resp[0] = FIDO2_ERR_OPERATION_DENIED;
            return 1;
        }
        if((engine->state.pin_locked_out || engine->pin.pin_retries == 0) &&
           (cmd == Fido2CmdMakeCredential || cmd == Fido2CmdGetAssertion ||
            cmd == Fido2CmdGetNextAssertion)) {
            resp[0] = FIDO2_ERR_PIN_BLOCKED;
            return 1;
        }
    }

    switch(cmd) {
    case Fido2CmdGetInfo:
        if(body_len != 0) {
            status = FIDO2_ERR_INVALID_LENGTH;
        } else {
            status = fido2_handle_get_info(engine, resp + 1, resp_capacity - 1, &out_len);
        }
        break;
    case Fido2CmdClientPin:
        fido2_queue_clear(engine);
        status = fido2_pin_handle_command(
            &engine->pin,
            engine->store_dir,
            fido2_now_ms(engine),
            body,
            body_len,
            resp + 1,
            resp_capacity - 1,
            &out_len);
        break;
    case Fido2CmdMakeCredential:
        fido2_queue_clear(engine);
        status = fido2_handle_make_credential(
            engine, body, body_len, resp + 1, resp_capacity - 1, &out_len);
        break;
    case Fido2CmdGetAssertion:
        fido2_queue_clear(engine);
        status = fido2_handle_get_assertion(
            engine, body, body_len, resp + 1, resp_capacity - 1, &out_len);
        break;
    case Fido2CmdGetNextAssertion:
        status = fido2_handle_get_next_assertion(engine, resp + 1, resp_capacity - 1, &out_len);
        break;
    case Fido2CmdCredMgmt:
        fido2_queue_clear(engine);
        status =
            fido2_handle_cred_mgmt(engine, body, body_len, resp + 1, resp_capacity - 1, &out_len);
        break;
    case Fido2CmdReset:
        if(body_len != 0) {
            status = FIDO2_ERR_INVALID_LENGTH;
        } else {
            status = fido2_handle_reset(engine);
        }
        break;
    case Fido2CmdSelection:
        if(body_len != 0) {
            status = FIDO2_ERR_INVALID_LENGTH;
        } else {
            status =
                fido2_request_approval(engine, Fido2PromptSelection, "Security Key", "Press OK");
        }
        break;
    case Fido2CmdConfig:
        fido2_queue_clear(engine);
        status = fido2_handle_config(engine, body, body_len);
        break;
    default:
        status = FIDO2_ERR_INVALID_COMMAND;
        break;
    }

    resp[0] = status;
    return (status == FIDO2_OK) ? (1U + out_len) : 1U;
}
