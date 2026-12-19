# flipware-auth (Mac)

Unlocks your PIN-locked Flipper over USB with a key that never leaves your Mac's
Secure Enclave. Each unlock needs Touch ID. The output is a standard WebAuthn
assertion, which the Flipper verifies. Protocol and threat model:
`documentation/HostAuth.md`.

**Status:** tested against a real Flipper in December 2026 (enrol, unlock, Touch ID
cancel, revoke, back-off, grants; `documentation/HostAuthHardwareTest.md` section A,
results in issue #43). The message format is also checked against OpenSSL.

## Set up on your own Mac and Flipper

Keys are made on your Mac and enrolled with your Flipper. Nothing in this repository is tied
to a particular computer or device.

You need:
- A Flipper on Flipware `flpw-002` or newer, with a PIN set.
- A Mac with a Secure Enclave and Touch ID, and the Xcode command line tools
  (`xcode-select --install`).

With the Flipper plugged in and **unlocked**, and no app open:

1. `git clone https://github.com/calvingunther66/Flipware.git`
2. `cd Flipware/scripts/hostauth-mac && swift build -c release` (or use the prebuilt binary
   below and run `./flipware-auth` in place of `.build/release/flipware-auth`)
3. `.build/release/flipware-auth enroll`, then hold OK on the Flipper when both show the
   same fingerprint.
4. Only for timed grants: `.build/release/flipware-auth enroll-grant`, and hold OK again.

From then on, `unlock` and `grant` work as below. To update the tool, pull and build again;
your enrolled keys stay. If you used grants before they needed `enroll-grant`, run step 4 once.

## Download (prebuilt universal binary)

Every Flipware release publishes a prebuilt universal macOS binary (Apple Silicon + Intel) — no Xcode or Swift toolchain needed:

1. Download `flipware-auth-macos.tar.gz` and `SHA256SUMS` from the [Flipware releases page](https://github.com/calvingunther66/Flipware/releases/latest) (or [flipware-fw.dev/releases](https://flipware-fw.dev/releases/)).
2. Verify the checksum and extract:

```sh
shasum -a 256 --check --ignore-missing SHA256SUMS
tar -xzf flipware-auth-macos.tar.gz
./flipware-auth setup --label "My MacBook"    # selftest, enroll (hold OK on Flipper), install LaunchAgent
```

`setup` installs a per-user LaunchAgent (`~/Library/LaunchAgents/dev.flipware.hostauth.plist`) in your Aqua GUI session so Touch ID prompts appear automatically when you plug in a locked Flipper Zero — even after closing the terminal or restarting your Mac.

Manage the background service at any time:

```sh
./flipware-auth service status      # check running state, plist path, and log path
./flipware-auth service install     # reinstall/update the LaunchAgent (for example after moving the binary)
./flipware-auth service uninstall   # stop and remove the LaunchAgent
```

Move `flipware-auth` to a directory on your `PATH` (for example `/usr/local/bin/flipware-auth`) and run `flipware-auth service install` if you want to run it from anywhere.

## Build from source

```sh
cd scripts/hostauth-mac
swift build -c release
.build/release/flipware-auth setup --label "My MacBook"    # selftest, enroll if needed, install LaunchAgent
.build/release/flipware-auth service status                # check background LaunchAgent status and log path
.build/release/flipware-auth service uninstall             # stop and remove the LaunchAgent
.build/release/flipware-auth enroll --label "My MacBook"   # Flipper unlocked; hold OK on it
.build/release/flipware-auth unlock                        # Flipper locked; Touch ID on the Mac
.build/release/flipware-auth watch                         # foreground watcher (used by the LaunchAgent)
.build/release/flipware-auth status
.build/release/flipware-auth enroll-grant                  # once, for timed grants; hold OK on the Flipper
.build/release/flipware-auth grant --hours 1.5             # one Touch ID, then unlocks need none for 1.5 h (max 2)
.build/release/flipware-auth revoke-grant                  # end the grant now
.build/release/flipware-auth forget                        # revoke on the Flipper, delete the local keys
.build/release/flipware-auth forget-grant                  # the same for the grant key only
.build/release/flipware-auth forget --local-only           # delete the local key only (lost Flipper)
.build/release/flipware-auth revoke-all                    # revoke every computer on the Flipper
```

## Timed grant (unlock without a fingerprint each time)

Run `flipware-auth enroll-grant` once, with the Flipper unlocked, and hold OK on it. Then
`flipware-auth grant [--hours N]` asks for Touch ID once. For up to N hours (default 1, at
most 2), `flipware-auth unlock` and `watch` (yours, or run by an agent as you) sign in
without another fingerprint. Then it ends by itself.

- **A second key.** macOS drops a Touch ID approval after about 10 minutes, so grants sign
  with their own Secure Enclave key, which takes one of the Flipper's 4 key slots. It is
  stored sealed: opening it needs Touch ID.
- **Ends by itself** at the deadline (a clock that keeps counting while the Mac sleeps),
  after `--max-unlocks` unlocks (default 25), on `revoke-grant`, on logout or restart.
  Ending means the background process exits and the opened key goes with it.
- The process exiting is what ends a grant, not the Secure Enclave. A program that managed
  to copy the key out of the running process could keep using it on this Mac until you run
  `forget-grant`. Details: `documentation/HostAuth.md`.
- `flipware-auth status` shows the grant and the time left. Every use is logged to
  `~/Library/Application Support/Flipware/hostauth/grant.log`.
- `unlock --no-grant` ignores an active grant and asks for Touch ID.
- `grant-selftest [--wait 660]` checks, with no Flipper, that the sealed key stays shut
  without Touch ID and keeps signing past 10 minutes once opened.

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
