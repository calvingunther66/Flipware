# flipware-auth (Mac)

Unlocks your PIN-locked Flipper over USB with a key that never leaves your Mac's
Secure Enclave. Each unlock needs Touch ID. The output is a standard WebAuthn
assertion, which the Flipper verifies. Protocol and threat model:
`documentation/HostAuth.md`.

**Status:** tested against a real Flipper in December 2026 (enrol, unlock, Touch ID
cancel, revoke, back-off, grants; `documentation/HostAuthHardwareTest.md` section A,
results in issue #43). The message format is also checked against OpenSSL.

## Download (prebuilt universal binary)

Every Flipware release publishes a prebuilt universal macOS binary (Apple Silicon + Intel) — no Xcode or Swift toolchain needed:

1. Download `flipware-auth-macos.tar.gz` and `SHA256SUMS` from the [Flipware releases page](https://github.com/calvingunther66/Flipware/releases/latest) (or [flipware-fw.dev/releases](https://flipware-fw.dev/releases/)).
2. Verify the checksum and extract:

```sh
shasum -a 256 --check --ignore-missing SHA256SUMS
tar -xzf flipware-auth-macos.tar.gz
./flipware-auth selftest
./flipware-auth enroll --label "My MacBook"   # Flipper unlocked; hold OK on it
./flipware-auth watch                         # unlock whenever a locked Flipper is plugged in
```

Move `flipware-auth` to a directory on your `PATH` (for example `/usr/local/bin/flipware-auth`) to run it from anywhere.

## Build from source

```sh
cd scripts/hostauth-mac
swift build -c release
.build/release/flipware-auth enroll --label "My MacBook"   # Flipper unlocked; hold OK on it
.build/release/flipware-auth unlock                         # Flipper locked; Touch ID on the Mac
.build/release/flipware-auth watch                          # unlock whenever a locked Flipper is plugged in
.build/release/flipware-auth status
.build/release/flipware-auth grant --hours 1.5              # one Touch ID, then unlocks need none for 1.5 h (max 2)
.build/release/flipware-auth revoke-grant                   # end the grant now
.build/release/flipware-auth forget                         # revoke on the Flipper, delete the local key
.build/release/flipware-auth forget --local-only            # delete the local key only (lost Flipper)
.build/release/flipware-auth revoke-all                     # revoke every computer on the Flipper
```

## Timed grant (unlock without a fingerprint each time)

`flipware-auth grant [--hours N]` asks for Touch ID once. For up to N hours (default 1, at
most 2), `flipware-auth unlock` and `watch` (yours, or run by an agent as you) sign in
without another fingerprint. Then it ends by itself.

- **Nothing is stored.** A small background process keeps the one approval in memory and signs
  only unlock assertions for your enrolled Flipper, through a Unix socket in the key folder
  (mode 0600, same user only). The private key stays in the Secure Enclave.
- **Fails closed.** It ends at the deadline (a clock that keeps counting while the Mac sleeps),
  after `--max-unlocks` unlocks (default 25), on `revoke-grant`, on logout or restart, or if the
  system drops the approval. macOS did that after about 16 minutes while the Mac was left alone (probably
  the screen locking), so keep the Mac awake and unlocked while you rely on a grant (`caffeinate -di`). Ending means the background process
  exits; after that, `unlock` asks for Touch ID again.
- `flipware-auth status` shows the grant and the time left. Every use is logged to
  `~/Library/Application Support/Flipware/hostauth/grant.log`.
- `unlock --no-grant` ignores an active grant and asks for Touch ID.
- `grant-selftest [--wait 330]` checks, with no Flipper, that one approval keeps signing (also
  past 5 minutes) and belongs to that process only. Run it once after building.

While a grant is active, any program running as you can unlock a Flipper that is plugged in.
Only grant when you want that.

Options:
- `--port /dev/cu.usbmodemflip_NAME1`: which Flipper to use. By default, the only one found.
- `--allow-password` (at enroll): accept Touch ID, an Apple Watch or the login password.
  - Without it, the key is tied to the Touch ID fingers enrolled today.
  - Adding or removing a finger invalidates the key. You then unlock with the PIN and enroll again.

Keys are stored per Flipper (by its UID) under
`~/Library/Application Support/Flipware/hostauth/`. The file holds the Secure
Enclave's wrapped key blob, which is useless on any other Mac.
