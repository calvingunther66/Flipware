/**
 * @file host_auth.h
 * Host sign-in: lets an enrolled computer unlock the PIN lock over USB with a
 * device-bound passkey (WebAuthn assertion from a Mac Secure Enclave key,
 * Windows Hello or a FIDO2 security key). See documentation/HostAuth.md.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <storage/storage.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Enrolled public keys (MAC-protected, epoch-bound to an RTC register) */
#define HOST_AUTH_KEYS_PATH     INT_PATH(".hostauth.keys")
#define HOST_AUTH_KEYS_TMP_PATH INT_PATH(".hostauth.tmp")

#define HOST_AUTH_MAX_HOSTS            (4u)
#define HOST_AUTH_HOST_LABEL_LEN       (30u)
#define HOST_AUTH_HOST_FINGERPRINT_LEN (8u)

typedef struct {
    char label[HOST_AUTH_HOST_LABEL_LEN];
    uint8_t fp[HOST_AUTH_HOST_FINGERPRINT_LEN];
    bool require_uv;
} HostAuthHostInfo;

typedef enum {
    HostAuthStatusOk,
    HostAuthStatusMissing,
    HostAuthStatusStorage,
    HostAuthStatusEnclave,
    HostAuthStatusIntegrity,
    HostAuthStatusRollback,
    HostAuthStatusNotFound,
} HostAuthStatus;

/** Register the `hostauth` CLI command in the main and the locked-mode registries. */
void host_auth_init(void);

/**
 * True if a key file exists. Cheap (no crypto), used to decide whether to keep
 * the USB CLI up in locked mode. The file's integrity is checked when it is used.
 */
bool host_auth_is_enrolled(void);

/** Called on every unlock (PIN or host): clears the host sign-in backoff. */
void host_auth_on_unlock(void);

/**
 * Forget every enrolled computer: invalidates every copy of the key file
 * (including ones in updater backups) by changing the epoch register, then
 * deletes the file. Returns true if no key file is left.
 */
bool host_auth_forget_all(void);

/**
 * List enrolled computers (label, 8-byte fingerprint, UV policy flag).
 * Writes up to max_hosts entries into hosts and sets *out_count.
 */
HostAuthStatus host_auth_list_hosts(HostAuthHostInfo* hosts, size_t max_hosts, size_t* out_count);

/**
 * Revoke one enrolled computer by its 8-byte fingerprint.
 * Advances the RTC epoch and saves atomically, or wipes all keys if it was the last one.
 */
HostAuthStatus host_auth_revoke_host(const uint8_t* fp);

/* Internal, shared by host_auth.c and host_auth_state.c */
uint32_t host_auth_new_epoch(uint32_t avoid);
void host_auth_backoff_clear(void);

#ifdef __cplusplus
}
#endif
