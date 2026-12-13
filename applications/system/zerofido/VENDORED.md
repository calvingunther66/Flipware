# Vendored: ZeroFIDO

- Upstream: https://github.com/MinorGlitch/zerofido
- Commit: `358ef94` (v0.8)
- Licence: GPL-3.0-or-later (`LICENSE`); `src/crypto/micro_ecc/` is micro-ecc, BSD-2-Clause
  (`src/crypto/micro_ecc/LICENSE.txt`). Notices: `THIRD_PARTY_NOTICES.md`.
- Kept: `src/`, `icon.png`, `LICENSE`, `THIRD_PARTY_NOTICES.md`.
- Not shipped: `tests/`, `host_tools/`, `docs/`, `tools/`, Python project files. CI fetches the upstream
  tarball at the pinned commit to run `tests/native` (`.github/workflows/zerofido.yml`).
- App id `zerofido`; data in `/ext/apps_data/zerofido/` (never `/ext/u2f/`).

## Local patches

1. `application.fam` replaced with a fixed manifest: USB profile only (`ZF_USB_ONLY`), diagnostics
   and dev flags off, `nfc_*.c` and diagnostics sources excluded, no env-var handling,
   `targets=["f7"]`, `fap_category="USB"`. Upstream's profile switches were removed.
2. Enclave-sealed internal flash PIN state anchor (`src/pin/store/internal.h`,
   `src/pin/store/state_store.c`, `src/store/bootstrap.c`): persists a sealed anchor under
   `INT_PATH(".zerofido_pin.state")` tracking PIN presence, monotonic generation, retry count,
   lockout state, and PIN hash digest; fails closed if `/ext/apps_data/zerofido/client_pin_v2.bin`
   is deleted or rolled back, removes the deletion fallback in `zf_pin_state_store_fail_closed`,
   lazily migrates existing v1 SD card PIN files, and clears the anchor only on explicit PIN clear
   or factory reset after all credential files are wiped.

## Updating

Fetch the new commit tarball, replace `src/`, `icon.png`, licence files, update the commit above and
the pin in `.github/workflows/zerofido.yml`, diff upstream's `application.fam` for new sources or flags.
