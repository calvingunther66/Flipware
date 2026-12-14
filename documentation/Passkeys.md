# Passkeys (FIDO2 / CTAP2) and U2F

Flipware's **U2F / Passkeys** app (`applications/main/u2f/`, SD `.fap`, `appid="u2f"`) supports **FIDO2 / CTAP2.1** passkeys and legacy **U2F (CTAP1 / `U2F_V2`)** over USB HID.

## Capabilities

- **Protocols:** `FIDO_2_1`, `FIDO_2_0`, and `U2F_V2` (`CTAPHID_INIT` capabilities: `WINK | CBOR`, with `MSG` enabled).
- **CTAP2.1 Passkey Management (`credentialManagement`, `0x0A`):** `getCredsMetadata`, `enumerateRPsBegin` / `enumerateRPsGetNextRP`, `enumerateCredentialsBegin` / `enumerateCredentialsGetNextCredential`, `deleteCredential`, and `updateUserInformation`, protected by `pinUvAuthToken` (`cm` permission) and Desktop unlock.
- **CTAP2.1 Config (`authenticatorConfig`, `0x0D`):** `toggleAlwaysUv` and `setMinPINLength` (persisted in `/int/.u2f_passkey.state` + RTC anti-rollback store; `enableEnterpriseAttestation` returns `CTAP2_ERR_UNSUPPORTED_OPTION`).
- **On-device Built-in UV D-pad PIN:** optional 4–8 direction/OK sequence entered directly on the Flipper (`getPinUvAuthTokenUsingUvWithPermissions` and `uv: true` prompts), with its own separate 8-attempt lockout counter persisted in `/int` + RTC and automatic fallback to `clientPIN` when not set or locked out.
- **Discoverable credentials (resident keys):** up to 32 passkeys stored under `/ext/u2f/passkeys/`, one enclave-sealed record per credential written atomically via temp-file + rename.
- **Legacy U2F compatibility:** existing `/ext/u2f/key.u2f`, `/ext/u2f/cnt.u2f`, and `/ext/u2f/assets/` files are kept untouched. Both CTAP1 `MSG` and CTAP2 `getAssertion` (including the `appid` extension) accept existing 64/65-byte Flipware U2F key handles.
- **Single monotonic counter:** CTAP1 and CTAP2 share `/ext/u2f/cnt.u2f` so the signature counter never decreases.
- **PIN (`clientPIN`):** Protocols 1 and 2 (`getRetries`, `getKeyAgreement`, `setPIN`, `changePIN`, `getPINToken`, `getPinUvAuthTokenUsingUvWithPermissions`, `getPinUvAuthTokenUsingPinWithPermissions`), 8 retries max, auth-blocked after 3 consecutive mismatches until USB reconnect.
- **Extensions:** `credProtect` (levels 1–3) and `hmac-secret`.
- **Attestation:** `none` by default; local per-device `packed` self-attestation on request (stored under `/ext/u2f/passkeys/att_*`, never reusing the factory U2F attestation key).
- **AAGUID:** `464c5057-3246-4944-4f32-303030303031` (`46 4C 50 57 32 46 49 44 4F 32 30 30 30 30 30 31`).

## On-Device Controls & Reset Rules

- **Ready screen:** Press **OK** to approve prompts, **Back** on prompts to deny (30 s timeout), **Right** on the Ready screen to open the menu (**Back** on the Ready screen exits the app).
- **Device UV PIN entry:** When prompted for your on-device D-pad PIN, enter 4–8 **Up / Down / Left / Right / OK** presses, **Back** to delete/cancel, and **Hold OK** to submit.
- **Menu → Device PIN (UV):** Set, change, or clear the on-device D-pad UV PIN (4–8 presses, separate 8-attempt lockout counter).
- **CTAP `reset` (`0x07`):** Only permitted within **10 seconds** of USB plug-in and requires **OK** confirmation. Erases passkeys and PIN; leaves the legacy U2F key intact.
- **Menu → Delete all passkeys:** Double-confirmed wipe of `/ext/u2f/passkeys/` (passkeys and PIN).
- **Menu → Reset legacy U2F key:** Separate, clearly worded action that regenerates `/ext/u2f/key.u2f` without touching passkeys.

## Security Note

Passkey private keys and metadata are encrypted with the Flipper Zero's hardware-unique secure enclave key, stored under random opaque filenames, and cannot be exported or migrated between devices. See [PasskeySecurity.md](PasskeySecurity.md) for the full threat model, anti-rollback design, and backup recommendations.

## Attribution

The CTAP2.0 engine, CBOR codec, and store design are adapted from [ZeroFIDO](https://github.com/MinorGlitch/zerofido) (commit `358ef94`, GPL-3.0-or-later, Copyright (C) 2026 Alex Stoyanov).

## ZeroFIDO (optional on-demand build)

[ZeroFIDO](https://github.com/MinorGlitch/zerofido) v0.8 (GPL-3.0-or-later) is no longer bundled in
default Flipware firmware releases so **U2F / Passkeys** is the single default USB passkey app. It
remains in the tree and buildable on demand for users who already hold credentials in
`/ext/apps_data/zerofido/`. ZeroFIDO keeps its own separate keys and data (`/ext/apps_data/zerofido/`
and `/int/.zerofido_pin.state`) and does not share or touch **U2F / Passkeys** data (`/ext/u2f/`).
Existing SD card files from earlier Flipware releases are not deleted on update. Only one USB mode
can be active at a time; close one app before opening the other.
Build: `./fbt SKIP_EXTERNAL=1 --extra-ext-apps=zerofido fap_zerofido`.
Source and local changes: `applications/system/zerofido/VENDORED.md`.

> [!WARNING]
> **Keep a backup sign-in method** for every account you register. Reflashing, wiping the SD card or
> losing the device loses the keys. The Flipper has no secure element; treat this as a convenience key.
