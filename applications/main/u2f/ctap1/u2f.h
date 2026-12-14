#pragma once

#ifdef __cplusplus
extern "C" {
#endif

#include <furi.h>

typedef enum {
    U2fNotifyRegister,
    U2fNotifyAuth,
    U2fNotifyAuthSuccess,
    U2fNotifyWink,
    U2fNotifyConnect,
    U2fNotifyDisconnect,
    U2fNotifyError,
    U2fNotifyLocked,
} U2fNotifyEvent;

typedef struct U2fData U2fData;

typedef void (*U2fEvtCallback)(U2fNotifyEvent evt, void* context);

U2fData* u2f_alloc(void);

bool u2f_init(U2fData* instance);

void u2f_free(U2fData* instance);

void u2f_set_event_callback(U2fData* instance, U2fEvtCallback callback, void* context);

void u2f_confirm_user_present(U2fData* instance);

uint16_t u2f_msg_parse(U2fData* instance, uint8_t* buf, uint16_t len);

void u2f_wink(U2fData* instance);

void u2f_set_state(U2fData* instance, uint8_t state);

/**
 * Increment and persist the shared monotonic signature counter (/ext/u2f/cnt.u2f).
 * Returns the new counter value, or 0 on overflow/write failure.
 */
uint32_t u2f_counter_next(U2fData* instance);

/**
 * Verify a Flipware U2F key handle (64-byte raw or 65-byte {len=64, hash, nonce})
 * against app_id_hash using the device key in /ext/u2f/key.u2f, and derive the
 * P-256 private key into out_priv_key.
 */
bool u2f_legacy_verify_and_derive(
    U2fData* instance,
    const uint8_t* handle_bytes,
    size_t handle_len,
    const uint8_t app_id_hash[32],
    uint8_t out_priv_key[32]);

/**
 * Regenerate the legacy U2F device key (/ext/u2f/key.u2f).
 * Invalidates all legacy U2F registrations; does not touch passkeys.
 */
bool u2f_reset_legacy_key(U2fData* instance);

#ifdef __cplusplus
}
#endif
