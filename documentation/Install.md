# Installing Flipware

Flipware installs like any Flipper firmware update: you give the Flipper an
update package and its updater does the rest. There are two ways to hand it
the package, and the same steps work whether the Flipper runs the official
firmware, Momentum, Unleashed or an older Flipware.

Get the files from the [latest release](https://github.com/calvingunther66/Flipware/releases/latest).

| File | Use it for |
| ---- | ---------- |
| `flipper-z-f7-update-<tag>.tgz` | Installing with qFlipper (the easy way) |
| `flipper-z-f7-update-<tag>.zip` | Installing from the SD card, without a computer app |
| `flipware-vgm-<tag>.uf2` | Video Game Module firmware for HDMI/USB desktop streaming and coprocessor offload (see [Install Video Game Module firmware](#install-video-game-module-firmware)) |
| `flipper-z-f7-full-<tag>.dfu` | Recovery only, when the Flipper does not boot (see [If it goes wrong](#if-it-goes-wrong)) |
| `flipper-z-f7-sdk-<tag>.zip` | Building apps against this release (API 88.3) |
| `catalog.json` and `*.fap` | Signed ABI-matched app catalog served at [flipware-fw.dev/apps](https://flipware-fw.dev/apps/) |
| `SHA256SUMS` | Checking that a download is intact |

`<tag>` is the release name, for example `flpw-001`. Releases whose name ends in
`-rcN` are release candidates, marked as pre-release on the releases page; use
them only if you want to help test.

`flpw-001` was published by hand, under the git tag `v1.0.0`. It has the `.tgz`,
the `.zip` and the SDK zip, but **no `.dfu` and no `SHA256SUMS`**. Releases from
`flpw-002` on are published by the release pipeline and have all five files.

## Before you start

- **Charge the Flipper** to at least 50%. An update that loses power halfway
  can leave it needing recovery.
- **Copy your SD card to your computer** if it holds anything you would miss.
  The update leaves your own files alone (see [What the update changes](#what-the-update-changes)),
  but a backup costs two minutes.
- **Optional: verify the download** (releases from `flpw-002` on). Put
  `SHA256SUMS` next to the files and run
  `sha256sum --check --ignore-missing SHA256SUMS` (on a Mac:
  `shasum -a 256 -c SHA256SUMS --ignore-missing`). To also cryptographically
  verify that a release archive, `.fap` app, or `flipware-auth` package came
  from an official `calvingunther66/Flipware` GitHub Actions build, run
  `gh attestation verify <file> --owner calvingunther66` (for example,
  `gh attestation verify flipper-z-f7-update-<tag>.tgz --owner calvingunther66`).
- Flipware is built for the Flipper Zero (hardware target `f7`). There is no
  package for other devices.

## Install on mobile (iOS & Android, Bluetooth)

You can install Flipware directly from your phone or tablet over Bluetooth using
the **Flipper Mobile App** — no computer or USB cable needed.

1. Install the **Flipper Mobile App** (iOS App Store or Android Google Play) and
   pair your Flipper Zero over Bluetooth.
2. Open [flipware-fw.dev/update](https://flipware-fw.dev/update/) (or
   [flipware-fw.dev/releases](https://flipware-fw.dev/releases/) or a GitHub
   release page) on your phone.
3. Choose the release you want and tap **Install via Flipper Mobile App** (or
   **Install on Mobile (Bluetooth)**). Your phone opens the Flipper Mobile App
   with the `.tgz` package pre-loaded.
4. Confirm the update in the Flipper Mobile App and keep the Flipper close to
   your phone until it finishes restarting.

If your browser does not hand off the link automatically, tap **Download .tgz
package**, open the **Flipper Mobile App**, go to **Options > Install from
file**, and pick the downloaded `.tgz`.

## Install with qFlipper

1. Download the `.tgz` from the release. Do not unpack it.
2. Open [qFlipper](https://flipperzero.one/update) and connect the Flipper over USB.
3. Click **Install from file**, choose the `.tgz` and wait.
4. The Flipper restarts several times and shows the updater screen while it
   works. Leave it connected until it is back at the main screen. The first
   start shows a short welcome slideshow.

### Subscribe to the update channel (`directory.json`)

qFlipper and custom updaters that support the Flipper update directory format
can subscribe directly to Flipware's `release` and `development` channels using:

```text
https://flipware-fw.dev/firmware/directory.json
```

(Also available at `https://flipware-fw.dev/directory.json`.)

## Install from the SD card

For when you have no computer handy, or qFlipper will not talk to the Flipper.

1. Download the `.zip` from the release. Its files (`update.fuf`, `Manifest`
   and the rest) are at the top level of the zip, with no folder around them.
2. On the SD card, make a folder for the update inside `update`, for example
   `SD/update/flipware`. Make `update` first if there is none. Extract the
   zip's contents into that folder, with an SD card reader or qFlipper's file
   manager. If your unzip tool already made a folder, copy that folder instead.
3. On the Flipper, open the file browser (press **Down** on the main screen),
   open `update`, then your folder, and run **Update** (the `update.fuf` file).
4. Wait for the updater to finish; the Flipper restarts on its own.

## Install Video Game Module firmware

If you have a Flipper Video Game Module (VGM), flash `flipware-vgm-<tag>.uf2`
onto its RP2040 to enable the 320×240 HDMI/USB desktop shell (including the
browser viewer at [flipware-fw.dev/vgm](https://flipware-fw.dev/vgm/)) and
RP2040 coprocessor offload over UART.

> **Stock VGM compatibility:** You do not need to flash the VGM just to mirror
> your Flipper screen over HDMI. Stock VGM firmware (`0.1.0`) continues to work
> with Flipware for standard HDMI mirroring over RPC, while USB display
> streaming and coprocessor offload require Flipware VGM firmware.

1. Download `flipware-vgm-<tag>.uf2` (and optionally `SHA256SUMS`) from the
   [latest Flipware release](https://github.com/calvingunther66/Flipware/releases/latest)
   or directly from [flipware-fw.dev/vgm](https://flipware-fw.dev/vgm/).
2. **Optional: verify the download.** Put `SHA256SUMS` in the same folder as
   the `.uf2` file and run `sha256sum --check --ignore-missing SHA256SUMS` (on
   a Mac: `shasum -a 256 -c SHA256SUMS --ignore-missing`), and verify official
   CI build provenance with
   `gh attestation verify flipware-vgm-<tag>.uf2 --owner calvingunther66`.
3. Disconnect the Video Game Module from your Flipper Zero (or turn the Flipper
   off).
4. Put the Video Game Module into **BOOTSEL** mode: hold down the **BOOT**
   button on the module, plug it into your computer with a USB-C data cable,
   and release the button once a removable USB drive named **`RPI-RP2`**
   appears.
5. Copy `flipware-vgm-<tag>.uf2` onto the **`RPI-RP2`** drive. The module
   flashes the firmware and reboots automatically (the `RPI-RP2` drive
   disconnects when flashing finishes).
6. Attach the Video Game Module to your Flipper Zero for HDMI output and
   coprocessor offload, or keep it connected over USB-C and open
   [flipware-fw.dev/vgm](https://flipware-fw.dev/vgm/) to view and control the
   desktop in your browser.

### Revert to Stock VGM firmware

To switch back to [Stock VGM 0.1.0](https://github.com/flipperdevices/video-game-module/releases/tag/0.1.0):

- Download the stock `.uf2` from the
  [Stock VGM 0.1.0 release](https://github.com/flipperdevices/video-game-module/releases/tag/0.1.0)
  and copy it onto the `RPI-RP2` drive in BOOTSEL mode (steps 3–5 above), or
- Follow the [official VGM update docs](https://docs.flipper.net/zero/video-game-module/firmware-update)
  to reinstall stock firmware using the Video Game Module Tool.

## Moving over from Momentum

Flipware is built on Momentum, so this is the smoothest switch.

- Install the package the usual way (above). There is nothing to uninstall first.
- **Settings carry over.** Momentum and Flipware keep their settings in the same
  place, so your lockscreen, menu, Sub-GHz and interface choices stay as they
  were. Settings that Flipware added start at their defaults.
- **Asset packs carry over.** Packs in `SD/asset_packs` are read the same way.
- **App compatibility (API 88.3).** Flipware uses **API 88.3**, whereas Momentum
  stays on API 87.1. Bundled apps are updated automatically, but third-party
  `.fap` apps built for Momentum 87.x will show an **"App Too Old"** warning on
  launch and fail to load if they use symbols removed in API 88.0 (such as the
  94 Infrared remote button icons moved into the Infrared app; `mjs_*` exports
  were removed in 88.0 and restored in 88.3). Replace them in one click from the
  [Flipware Apps catalog](https://flipware-fw.dev/apps/) or rebuild unlisted apps
  with `flipper-z-f7-sdk-<tag>.zip`.
- **Names change.** The boot screen, updater and passport say Flipware, and
  the settings app is called Flipware settings. Menu paths in Momentum guides
  that say `Momentum` are `Flipware` here.
- **First boot.** You will not see the one-time welcome slideshow again: the
  updater remembers that a Momentum-family firmware has already shown it
  (see [OTA.md](OTA.md#first-boot-flag)).

If you would rather go back, install the Momentum `.tgz` the same way.

## Moving over from the official firmware

The same steps work from the official firmware (OFW), from Unleashed and from
other custom firmware.

- **Your saved signals, cards and keys are kept**: Sub-GHz, NFC, RFID, iButton,
  Infrared and Bad KB files live on the SD card and the update does not touch
  them. Internal settings and pairings (Bluetooth, desktop, name) are backed up
  before the update and put back afterwards.
- **A new menu.** Flipware has the Momentum interface: more settings, the lock
  screen with extra tiles, asset packs. Settings for these start at defaults.
- **App compatibility (API 88.3).** Each `.fap` app is built for one API
  version, and the major number has to match the firmware's. Flipware is on
  **API 88.3** (Momentum is on 87.1; the Official Firmware is on 88.5). Apps
  built for an older major (87.x) show **"App Too Old"** and fail if they call
  removed symbols (such as the 94 Infrared remote button icons moved in API
  88.0; `mjs_*` exports were removed in 88.0 and restored in 88.3). Official
  Firmware apps built for API 88.5 may show **"App Too New"** or fail to map if
  they call symbols added after 88.3. Bundled apps in the update work out of the
  box; install ABI-matched third-party apps from the
  [Flipware Apps catalog](https://flipware-fw.dev/apps/), or rebuild unlisted
  apps with `flipper-z-f7-sdk-<tag>.zip`.
- **To go back**, install the official `.tgz` (qFlipper's own **Update**
  button does it for you).

## What the update changes

- The firmware and the radio stack, if the package carries a newer one. The
  radio update takes the longest and restarts the Flipper a few times.
- Files on the SD card that came with the previous firmware (its bundled apps,
  asset packs and databases) are removed and replaced by the ones in the new
  package. **Files you added yourself are never removed.** A bundled file you
  edited by hand is replaced, so keep a copy of anything like that.
- Everything else on the SD card stays as it is.
- **A package you build yourself with `SKIP_EXTERNAL=1` carries none of the
  bundled apps.** Installing it removes the ones the previous package brought,
  including their folders (for example `apps/GPIO/ESP`, `apps/GPIO/FlipperHTTP`).
  Install a release or CI package to get them back; `./fbt updater_package` prints a
  warning when `SKIP_EXTERNAL` is set.

## If it goes wrong

- **The updater shows an error code** such as `[2-30]`: the codes are listed in
  [OTA.md](OTA.md#ota-update-error-codes). Most are fixed by trying again with
  the SD card reseated, or by installing with qFlipper instead of from the SD card.
- **Update from SD card finds nothing**: the folder has to be inside `SD/update`
  and the folder you open must contain the `update.fuf` file directly, not
  another folder around it.
- **The Flipper does not boot.** Put it in DFU mode using one of these methods:
  - **Software DFU (standard):** hold `LEFT + BACK` for about 5 seconds, release
    `BACK` until the blue LED and DFU screen appear, then release `LEFT`.
  - **Hardware DFU (unresponsive screen):** unplug USB and any external power,
    hold `OK + BACK` for 30 seconds, release both (the screen stays blank), then
    plug USB back in.
  - **From the menu (if it still boots):** open
    **Settings > Power > Reboot > Firmware Upgrade**.

  Then open [qFlipper](https://flipperzero.one/update) and either click
  **Repair** to recover to official firmware, or click **Install from file** and
  flash a `.dfu` file. Releases before `flpw-002` do not include a `.dfu`, so
  use **Repair** to recover to official firmware or flash a `flpw-002` or newer
  `.dfu`. The `.dfu` replaces the firmware only and does not touch the radio
  stack, so run a normal `.tgz` update afterwards if the radio needs one. For
  full step-by-step instructions and additional hardware reset combos, see the
  [Official Firmware recovery guide](https://docs.flipper.net/zero/basics/firmware-update/firmware-recovery)
  and [KeyCombo.md](KeyCombo.md).
- **Anything else**: [open an issue](https://github.com/calvingunther66/Flipware/issues/new/choose)
  with the firmware you came from and what the screen showed.
