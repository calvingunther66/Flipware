# Emulator checks in CI

Every Build run that is not for a tag ends with
the **Emulator checks** workflow ([emulator.yml](../workflows/emulator.yml)). It takes the update package that Build
made, starts it in [FlipperEmu](https://github.com/calvingunther66/FlipperEmu) (QEMU
with the Flipper Zero board), and runs these checks, each in its own job with a
15 minute limit:

| Job (the name that Actions shows) | Check | What it shows |
|---|---|---|
| `emulator / emulator (smoke)` | `scripts/smoke_test.py` | boots, SD card, buttons, screen, USB CLI, IR, Sub-GHz, RFID, iButton, NFC, reboot |
| `emulator / emulator (update)` | `scripts/update_check.py` | an update package installs through the firmware's updater |
| `emulator / emulator (vgm)` | `scripts/vgm_check.py --coproc` | the Video Game Module link and Flipware's coprocessor offload |
| `emulator / emulator (vgm2)` | `vgm_v2.py` (in this folder) | version 2 of the coprocessor protocol: hello, windows, events, buses on the breakout pins (from the CLI, a script and the GPIO app), Bad KB and a remote with an air mouse on the module's USB port, a module that restarts. FlipperEmu's own module speaks version 1 |
| `emulator / emulator (bench)` | `vgm_bench.py` (in this folder) | the VGM Bench app and `vgm la` with a modelled bench: captures, waveform, decoders, VCD file, scope, generator. The screens are compared with `vgm_bench_screens/`; after a wanted change, `--golden` writes them anew and `--shots DIR` keeps pictures |
| `emulator / emulator (ble)` | `scripts/ble_check.py` | the radio stack starts, a phone pairs, RPC over BLE |
| `emulator / emulator (uart)` | `scripts/uart_check.py` | the header's serial ports and the expansion link |
| `emulator / emulator (lock)` | `scripts/lock_check.py` | a module on the expansion port cannot unlock a PIN-locked Flipper |
| `emulator / emulator (slots)` | `slots_check.py` (in this folder) | NFC, Sub-GHz and RFID load into flash when needed, and again after damage, a bad SD card or a power loss halfway; see `documentation/ModuleSlots.md` |
| `emulator / emulator (fwbugs)` | `scripts/fwbugs_check.py` | the storage RPC, the ISO14443-3B dump and the NFC app's exit survive the inputs that used to crash them (FW-01, FW-02, FW-06; its FW-04/19 fuzz run is off until FW-05 is fixed; see `documentation/FirmwareBugTriage.md`) |
| `emulator / emulator (ram)` | this repository's `scripts/ram_headroom_check.py` | free heap at idle, in Sub-GHz, NFC, Bad KB and an SD app, and Sub-GHz Read with a phone connected keeps 10 KB and lives through 56 signals (see `documentation/RamHeadroom.md`) |
| `emulator / emulator (subghz)` | this repository's `scripts/subghz_read_check.py` | Sub-GHz Read decodes the unit tests' recorded remotes at 433, 315 and 868 MHz, a received signal opens, is sent and leaves Read working, and signals that come while one or the settings are open don't crash the app and are in the list after (see `documentation/SubGhzPlugins.md`) |
| `emulator / emulator (menus)` | this repository's `scripts/menu_style_check.py` | every main-menu style loads from the SD card, moves and opens an app, and the menu shows List without the style's file (see `documentation/MenuStylePlugins.md`) |

Make a job a required check in the `dev` ruleset only after several green runs, and
use the name in the table exactly: a required name that never reports blocks every pull
request.

When a job fails, its **Summary** has the end of the check's output, and the run has an
artifact `emulator-<check>` with the full output, the logs of the emulated device
(`devices-<check>.tgz`) and its screenshots and recordings (smoke test: `screens/`).

## The image

QEMU takes about 6 minutes to build, so pushes to `dev` publish it once into a container
image, `ghcr.io/calvingunther66/flipware-emulator`, tagged with a hash of `Dockerfile`
and `flipperemu.pin` (the `emulator-image` job in `build.yml`, about 10 minutes on a
cache miss). Pull requests and manual runs never push to GHCR (`packages: read` only):
when the image for the current hash is already in GHCR they pull it directly, and on a
cache miss they build the image locally and pass it to the `check` jobs through a
short-lived (1-day) workflow artifact.

- `flipperemu.pin` is the FlipperEmu commit the image is built from. To move to a newer
  FlipperEmu, put its commit hash there (the full 40 characters) in a pull request; that
  pull request builds and tests an ephemeral local artifact without pushing to GHCR, and
  merging to `dev` publishes the new image to GHCR for subsequent runs. Nothing else
  changes by itself, so a FlipperEmu push cannot turn Flipware's pull requests red.
- `run-check.sh`, `slots_check.py` and `vgm_v2.py` are not in the image: the workflow
  mounts this folder, so a change to how the checks are run does not rebuild QEMU.
- The image is built on Python 3.13: FlipperEmu's launcher needs 3.13 or newer (3.12's
  argparse rejects commands such as `uart send --hex 41 42`).
- Pull requests from forks run the emulator checks too: they only need read-only pulls
  from GHCR or an ephemeral workflow artifact, never registry write access.

## Running it by hand

On the repository's Actions tab, **Emulator checks** > Run workflow, with the ID of a
Build run (the number after `/actions/runs/` in its URL, not the `#N` run number) to
use that run's firmware. Handy when changing the workflow or a check, because it does
not wait for a new build. (GitHub offers the button only once the workflow is on `dev`.)

On a machine with FlipperEmu built, one check is:

    .github/emulator/run-check.sh lock path/to/firmware-folder out
    # FLIPPEREMU_HOME=~/FlipperEmu if it is not in /opt/flipperemu
