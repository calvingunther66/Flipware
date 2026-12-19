# flipware-auth for Windows and Linux

Unlocks a PIN-locked Flipper with a device-bound FIDO2 credential:
- **Windows:** Windows Hello, or a security key, through the Windows WebAuthn API.
- **Linux:** a FIDO2 security key over USB.

Synced passkeys are refused, because the Flipper rejects them.
See `documentation/HostAuth.md`.

**Status:** written against python-fido2 2.x. `selftest` passes, and it was run
against a real Flipper in December 2026 (`documentation/HostAuthHardwareTest.md`
section B; issue #43 says with which authenticator).

## Download (prebuilt binaries)

Every Flipware release publishes standalone executables for Windows and Linux — no Python installation needed:

- **Windows (64-bit):** `flipware-auth-windows.zip` from the [Flipware releases page](https://github.com/calvingunther66/Flipware/releases/latest) (or [flipware-fw.dev/releases](https://flipware-fw.dev/releases/)).
- **Linux (x86_64):** `flipware-auth-linux.tar.gz` (includes `flipware-auth` and `70-flipware-hostauth.rules`).
- **Checksums:** verify your download against `SHA256SUMS` from the same release.

### Windows quick start

```powershell
# Verify checksum against SHA256SUMS, then extract flipware-auth-windows.zip
.\flipware-auth.exe setup --label "Desk PC"     # selftest, enroll (hold OK on Flipper), install logon service
```

`setup` registers a per-user interactive logon task (or Startup folder launcher if Task Scheduler access is restricted) that runs `flipware-auth.exe watch` without a visible console window so Windows Hello and security key dialogs appear automatically after sign-in.

Check or remove the background service at any time:

```powershell
.\flipware-auth.exe service status
.\flipware-auth.exe service uninstall
```

### Linux quick start (with udev rules)

```sh
sha256sum --check --ignore-missing SHA256SUMS
tar -xzf flipware-auth-linux.tar.gz
sudo cp 70-flipware-hostauth.rules /etc/udev/rules.d/
sudo udevadm control --reload-rules && sudo udevadm trigger
# Unplug and replug your Flipper Zero and FIDO2 security key
./flipware-auth setup --label "Linux Box"       # selftest, enroll (hold OK on Flipper), install user service
```

`setup` installs and starts `~/.config/systemd/user/flipware-auth.service`. When running in the background without a terminal, `flipware-auth` sends a desktop notification via `notify-send` (if installed) when your security key needs a touch, and prompts for your FIDO2 PIN via a graphical `pinentry` (or `zenity`/`kdialog`/`ssh-askpass`) helper if required.

Check or remove the background service at any time:

```sh
./flipware-auth service status
./flipware-auth service uninstall
```

## Commands

```sh
flipware-auth setup [--label "Desk PC"]         # guided setup: selftest, prerequisites, enroll if needed, install service
flipware-auth service install                   # install/update and start the per-user background watcher
flipware-auth service status                    # show background watcher running state and service/log paths
flipware-auth service uninstall                 # stop and remove the per-user background watcher
flipware-auth selftest
flipware-auth enroll --label "Desk PC"          # Flipper unlocked; hold OK on it
flipware-auth unlock [--no-grant]               # Flipper locked
flipware-auth watch [--no-grant]                # poll USB every 2 s and unlock newly attached locked Flippers
flipware-auth grant [--hours 1] [--max-unlocks 25]  # timed grant (max 2 hours)
flipware-auth revoke-grant                      # end an active timed grant now
flipware-auth status                            # Flipper lock, key, and grant status
flipware-auth forget [--local-only]
flipware-auth revoke-all
```

### Timed grant limits

- Maximum duration is **2 hours** (larger `--hours` values are rejected, not clamped) and default cap is **25 unlocks** (`--max-unlocks`), measured on a monotonic clock.
- The grant lives only in the background helper process's memory behind a local IPC endpoint (Windows named pipe with owner-only DACL; Linux Unix socket `0600` with `SO_PEERCRED` check). No unencrypted session tokens are written to disk.
- **Fail-closed:** if the authenticator requires fresh user presence or verification, the grant stops immediately and `unlock` falls back to interactive approval.
- **Linux hardware security key note:** USB FIDO2 security keys enforce physical touch (`UP`) in hardware on every assertion. `grant` never bypasses user presence; it surfaces this hardware limit and fails closed when fresh touch or PIN is required.

## Run from source (Python)

```sh
pip install "fido2>=2.2,<3" pyserial "cryptography>=42,<51"
python flipware_auth_fido2.py selftest
python flipware_auth_fido2.py enroll --label "Desk PC"    # Flipper unlocked; hold OK on it
python flipware_auth_fido2.py unlock                       # Flipper locked
python flipware_auth_fido2.py watch                        # unlock whenever a locked Flipper is plugged in
python flipware_auth_fido2.py grant --hours 1              # timed grant (max 2 h)
python flipware_auth_fido2.py revoke-grant
python flipware_auth_fido2.py status
python flipware_auth_fido2.py forget [--local-only]
python flipware_auth_fido2.py revoke-all
```

On Linux the security key and Flipper serial port need udev access — install `70-flipware-hostauth.rules` as shown above.
