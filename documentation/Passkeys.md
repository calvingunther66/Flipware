# Passkeys (ZeroFIDO)

Flipware bundles [ZeroFIDO](https://github.com/MinorGlitch/zerofido) (v0.8, GPL-3.0-or-later) as an
SD-card app (category USB). Plugged in over USB, the Flipper acts as a FIDO2/CTAP2 security key: sites
that accept security keys or passkeys can register it and ask you to approve each sign-in on the
Flipper. The NFC mode is not built.

> [!WARNING]
> **Keep a backup sign-in method** (another key, authenticator app, recovery codes) for every account
> you register. If you reflash the Flipper, wipe the SD card or lose the device, the keys are gone.
> This is an experimental app.

## The honest limit

The Flipper has no secure element for these keys. They are stored in the app's data on the SD card,
protected with the device's own crypto key. Someone who has your Flipper and can reflash it can use
the keys. Treat it as a convenience key, not a hardware-grade one. Set the PIN in the app.

## Relation to the U2F app

- ZeroFIDO has its own keys and data (`/ext/apps_data/zerofido/`). The U2F app uses `/ext/u2f/`.
  They do not share or touch each other's data.
- Registrations made with the U2F app keep working and are not affected.
- Only one USB mode can be active at a time; close one app before opening the other.
- Issue #172 will merge this into the U2F app; this page will be updated then.

## Building

`./fbt SKIP_EXTERNAL=1 --extra-ext-apps=zerofido fap_zerofido`. Source and local changes:
`applications/system/zerofido/VENDORED.md`.
