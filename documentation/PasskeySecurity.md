# Passkey Store Security & Threat Model

Flipware's FIDO2/CTAP2 passkey store (`applications/main/u2f/`) is designed to protect passkey secrets and metadata against casual SD-card inspection and rollback, while being transparent about the hardware limits of the Flipper Zero.

## Store Architecture

- **Whole-record enclave sealing:** Every passkey in `/ext/u2f/passkeys/*.pk` is serialized as CBOR, encrypted end-to-end (RP ID, user ID, user name, display name, public key, wrapped private key, and `hmac-secret` material) with AES-256-CBC using the Flipper Zero hardware-unique enclave key (`FURI_HAL_CRYPTO_ENCLAVE_UNIQUE_KEY_SLOT`), and authenticated with HMAC-SHA256 using an enclave-derived MAC key.
- **Opaque filenames:** Passkey files use random 16-byte hex filenames (`<32-hex>.pk`). The SD card directory listing reveals only how many passkeys exist, not which sites or accounts they belong to.
- **Anti-rollback state (`/int` + on-MCU RTC backup registers):** A 60-byte enclave-sealed and authenticated state record (`/int/.u2f_passkey.state`) stores the monotonic store generation, signature counter floor, remaining `clientPIN` and on-device UV PIN retries, permanent lockout flags, `minPINLength`, and `always_uv` / first-run warning flags. This state is anchored in two on-MCU STM32WB55 RTC backup registers (`FuriHalRtcRegisterPasskeyEpoch` and `FuriHalRtcRegisterPasskeyTag`).
- **Desktop PIN lock link:** When the Flipper's Desktop PIN lock (`FuriHalRtcFlagLock`) is active, CTAP2 credential creation, assertion, PIN, credential management, config, selection, and reset commands are refused (`CTAP2_ERR_OPERATION_DENIED`, `"Unlock Flipper first"`).
- **Separate 8-wrong-PIN lockouts:** `clientPIN` and the on-device D-pad UV PIN each maintain an independent 8-attempt lockout counter in `/int` + the MCU RTC anchor. If the on-device UV PIN locks out (`CTAP2_ERR_UV_BLOCKED`), `clientPIN` remains available as a fallback. After 8 wrong `clientPIN` attempts, the store locks (`CTAP2_ERR_PIN_BLOCKED`) until an explicit CTAP2 `reset` (within 10s of USB connect with **OK** press) or on-device **Menu → Delete all passkeys**.
- **Optional `Always UV`:** Can be toggled in **Menu → Always UV** to require FIDO2 PIN verification on every credential creation and sign-in.

## Threat Model

| Attacker / Scenario | Outcome |
|---|---|
| **SD card only** (lost/stolen SD card or card reader dump) | **Protected.** Passkey records, RP IDs, user names, and private keys are AES-256-CBC encrypted + HMAC-SHA256 authenticated under the hardware enclave key; filenames are random 16-byte hex IDs. The attacker learns only the approximate number of stored passkeys. |
| **Old SD backup restored** (attacker copies back an older `/ext` / `/int` snapshot while MCU battery is intact) | **Detected & blocked.** On start, `generation` and `PasskeyTag` are checked against `FuriHalRtcRegisterPasskeyEpoch` and `FuriHalRtcRegisterPasskeyTag`. Older `/int` state or deleted `/int` state is rejected (`"Passkey rollback detected!"`), PIN retries cannot be restored, and the signature counter floor is preserved. |
| **Unlocked Flipper briefly** (physical access for a few seconds without reflash) | **Protected by Desktop lock & UP/UV.** If Desktop PIN lock is enabled and locked, CTAP2 operations are refused (`"Unlock Flipper first"`). When unlocked, every `makeCredential`, `getAssertion`, and `reset` requires an explicit **OK** press on the device, and (if a FIDO2 PIN is set or `Always UV` is on) the FIDO2 PIN, locking out permanently after 8 wrong guesses. |
| **Flipper + time + reflash** (physical possession with DFU/SWD access) | **NOT protected.** The Flipper Zero has no discrete secure element, and DFU/SWD debug paths remain open for normal firmware updates. An attacker with physical possession and time can flash custom firmware that asks the STM32WB55 radio core's enclave to unwrap keys or resets the MCU backup registers. |
| **Cold battery-pull + old SD backup** (complete power loss clears MCU RTC backup registers to `0`) | **Degraded (documented limit).** When RTC backup registers read `0` on cold boot and `/int/.u2f_passkey.state` is intact and enclave-valid, Flipper re-anchors RTC from `/int` so normal users don't lose passkeys on battery drain. Consequently, an attacker who both pulls the battery *and* restores an older enclave-sealed SD snapshot from the same Flipper bypasses generation rollback detection. |
| **Compromised host computer** | **Limited protection.** A compromised host cannot extract private keys from the Flipper, but can request assertions for sites while you approve prompts or supply a valid PIN. Always verify the RP ID and account shown on the Flipper screen before pressing **OK**. |

## Practical Advice

- **Register a second security key** (or keep another recovery/2FA method) on important accounts. Because keys are bound to your Flipper's hardware enclave and are **never exported**, losing or damaging the Flipper means losing access to those passkeys.
- **Enable Flipper's Desktop PIN lock** and set a **FIDO2 PIN** (and optionally **Always UV: ON** in the U2F menu) to protect against brief physical access.
