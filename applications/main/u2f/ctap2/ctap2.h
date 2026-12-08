/*
 * FIDO2 / CTAP2.0 Engine for Flipware U2F app.
 * Adapted from ZeroFIDO (https://github.com/MinorGlitch/zerofido, commit 358ef94)
 * Copyright (C) 2026 Alex Stoyanov
 * Licensed under GPL-3.0-or-later.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../store/passkey_store.h"
#include "pin.h"
#include "types.h"

typedef enum {
    Fido2ApprovalApproved = 0,
    Fido2ApprovalDenied,
    Fido2ApprovalTimeout,
    Fido2ApprovalCanceled,
} Fido2ApprovalResult;

typedef enum {
    Fido2PromptMakeCredential = 0,
    Fido2PromptGetAssertion,
    Fido2PromptReset,
    Fido2PromptSelection,
} Fido2PromptType;

typedef Fido2ApprovalResult (
    *Fido2ApprovalFn)(Fido2PromptType type, const char* rp_id, const char* account, void* context);

typedef uint32_t (*Fido2CounterNextFn)(void* context);

typedef bool (*Fido2LegacyDeriveFn)(
    const uint8_t* handle,
    size_t handle_len,
    const uint8_t app_id_hash[32],
    uint8_t out_priv_key[32],
    void* context);

typedef void (*Fido2NotifyFn)(void* context);
typedef uint32_t (*Fido2NowMsFn)(void* context);
typedef bool (*Fido2IsLockedFn)(void* context);
typedef void (*Fido2LockedNotifyFn)(void* context);
typedef Fido2ApprovalResult (*Fido2UvInputFn)(
    const char* rp_id,
    uint8_t retries_left,
    bool retry_warning,
    char* out_seq,
    size_t out_seq_cap,
    void* context);

typedef struct {
    char store_dir[128];
    PasskeyStoreState state;
    Fido2CredentialStore store;
    Fido2PinState pin;
    uint32_t usb_connect_ms;
    bool usb_connected;

    /* Assertion queue for getNextAssertion */
    bool queue_active;
    uint32_t queue_expires_ms;
    uint16_t queue_indices[FIDO2_MAX_CREDENTIALS];
    uint8_t queue_count;
    uint8_t queue_pos;
    bool queue_uv_verified;
    bool queue_up;
    uint8_t queue_client_data_hash[FIDO2_CLIENT_DATA_HASH_LEN];
    char queue_rp_id[FIDO2_MAX_RP_ID_LEN];

    /* Credential management enumeration state */
    bool cm_rp_active;
    uint16_t cm_rp_indices[FIDO2_MAX_CREDENTIALS];
    uint8_t cm_rp_count;
    uint8_t cm_rp_pos;
    bool cm_cred_active;
    uint16_t cm_cred_indices[FIDO2_MAX_CREDENTIALS];
    uint8_t cm_cred_count;
    uint8_t cm_cred_pos;

    /* Callbacks */
    Fido2ApprovalFn approval_fn;
    Fido2CounterNextFn counter_fn;
    Fido2LegacyDeriveFn legacy_derive_fn;
    Fido2NotifyFn notify_success_fn;
    Fido2NowMsFn now_ms_fn;
    Fido2IsLockedFn is_locked_fn;
    Fido2LockedNotifyFn locked_notify_fn;
    Fido2UvInputFn uv_input_fn;
    void* cb_context;
} Fido2Engine;

bool fido2_engine_init(
    Fido2Engine* engine,
    const char* store_dir,
    Fido2ApprovalFn approval_fn,
    Fido2CounterNextFn counter_fn,
    Fido2LegacyDeriveFn legacy_derive_fn,
    Fido2NotifyFn notify_success_fn,
    Fido2NowMsFn now_ms_fn,
    void* cb_context);

void fido2_engine_deinit(Fido2Engine* engine);

void fido2_engine_set_lock_callbacks(
    Fido2Engine* engine,
    Fido2IsLockedFn is_locked_fn,
    Fido2LockedNotifyFn locked_notify_fn);

void fido2_engine_set_uv_callback(Fido2Engine* engine, Fido2UvInputFn uv_input_fn);

bool fido2_engine_is_rollback_detected(const Fido2Engine* engine);
bool fido2_engine_get_always_uv(const Fido2Engine* engine);
bool fido2_engine_set_always_uv(Fido2Engine* engine, bool always_uv);
uint8_t fido2_engine_get_min_pin_length(const Fido2Engine* engine);
bool fido2_engine_get_warning_seen(const Fido2Engine* engine);
bool fido2_engine_mark_warning_seen(Fido2Engine* engine);
bool fido2_engine_wipe_and_reset(Fido2Engine* engine);

void fido2_engine_on_usb_connect(Fido2Engine* engine);
void fido2_engine_on_usb_disconnect(Fido2Engine* engine);

/**
 * Handle a CTAPHID_CBOR request:
 *   req[0] = CTAP2 command byte, req[1..req_len-1] = CBOR payload
 *   resp[0] = CTAP2 status byte, resp[1..*resp_len-1] = CBOR payload
 * Returns total bytes written to resp (always >= 1 on valid call).
 */
size_t fido2_engine_handle_cbor(
    Fido2Engine* engine,
    const uint8_t* req,
    size_t req_len,
    uint8_t* resp,
    size_t resp_capacity);
