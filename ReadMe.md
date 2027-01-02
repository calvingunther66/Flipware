<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset=".github/assets/flipware_logo_dark.png">
    <source media="(prefers-color-scheme: light)" srcset=".github/assets/flipware_logo_light.png">
    <img alt="Flipware" src=".github/assets/flipware_logo_light.png" width="400">
  </picture>
</p>

<h3 align="center">Open-source custom firmware for Flipper Zero</h3>

Flipware is an independent, open-source firmware for the Flipper Zero. It
started as a fork of [Momentum](https://github.com/Next-Flip/Momentum-Firmware),
which in turn builds on the [Official Firmware](https://github.com/flipperdevices/flipperzero-firmware)
and [Unleashed](https://github.com/DarkFlippers/unleashed-firmware), and since
2026-11-27 it no longer follows any of them
([independence note](documentation/UpstreamSync.md)). It keeps what it inherited
and adds its own work on expansion hardware, with its own look and its own
release rules.

Flipware is not affiliated with Flipper Devices Inc. or the Momentum team.
"Flipper Zero" is a trademark of Flipper Devices Inc. and is used here only to
say which device this firmware runs on.

## What Flipware adds

- **Video Game Module desktop (preview).** The VGM can show a full desktop over
  HDMI: a live mirror of the Flipper screen, a file browser for the SD card and
  an app dock, driven by keyboard and mouse.
- **USB display stream (preview).** The same desktop streams out of the VGM's
  own USB-C port, so a computer can act as its screen and keyboard.
- **Coprocessor offload.** The Flipper can hand compute jobs to the VGM's
  RP2040 over the expansion link, with DMA receive on the Flipper side. The
  module picks the link speed: Flipware's VGM firmware asks for 2,000,000 baud
  and the stock module for 1,843,200. This is no speed-up for per-byte work such
  as CRC or hashing; it pays off for jobs with a small payload and a lot of
  compute.
- **More pins on the Video Game Module.** With the same VGM firmware, the 11
  pins on the module's breakout work from the Flipper: digital, analog and edge
  events, PWM, I2C, SPI and a UART. Use them from the `vgm` command, from
  JavaScript, or under GPIO > Video Game Module.
- **Type through the Video Game Module.** Bad KB and a remote app can use the
  module's own USB-C port, so the Flipper's USB stays free for the CLI or
  qFlipper. The remotes also have an air mouse that uses the module's motion
  sensor.

**About the preview label.** The desktop and the display stream run on
Flipware's own VGM firmware, [video-game-module](https://github.com/calvingunther66/video-game-module)
(branch `flipware`). You can view and interact with the USB display
stream in Chromium browsers using the
[Flipware VGM USB Viewer](https://flipware-fw.dev/vgm/), or in a window of its
own with `python3 scripts/vgm_display.py`. The VGM firmware has no
release yet, so both features stay in preview until Stage 3 of the
[roadmap](ROADMAP.md#stage-3-the-video-game-module-platform) ships them in a
released build. The Flipper-side code for coprocessor offload is in this
repository; the RP2040 side is part of the same VGM firmware work.

- **Unlock from your computer.** A Mac (Touch ID) or a Windows or Linux
  computer (Windows Hello or a security key) can unlock the PIN lock over USB.
  Each computer enrolls its own key with your Flipper, and you confirm it on the
  device. Set it up with [the Mac tool](scripts/hostauth-mac/README.md) or
  [the Windows and Linux tool](scripts/hostauth-fido2/README.md).

What it inherited is still here: asset packs, the main menu and lock screen
customisation, Bad KB, and the extended Sub-GHz and NFC tools.

**App compatibility (API 88.5).** Flipware uses **API 88.5** (and still defines
`FW_ORIGIN_Momentum` for source-level checks), whereas Momentum stays on API
87.1 and the Official Firmware is on API 88.5. Because the major API version
changed from 87 to 88, third-party `.fap` apps built for Momentum 87.x show an
`"App Too Old"` warning on launch and fail to load if they reference symbols
removed in API 88.0 (such as the 94 Infrared remote button icons moved into the
Infrared app; `mjs_*` exports were removed in 88.0 and restored in 88.3).
Official Firmware apps built for API 88.5 may fail if they use Official-only
symbols not exported by Flipware. Install ABI-matched `.fap` apps over USB from the
[Flipware Apps catalog](https://flipware-fw.dev/apps/), or rebuild unlisted apps
against `flipper-z-f7-sdk-<tag>.zip` from the latest release.

## Roadmap

What is planned for the next year, stage by stage, is in
[ROADMAP.md](ROADMAP.md). Each stage has a tracking issue labelled `roadmap`.

## Wiki and support

How to use each Flipware feature, which ones have been tested on a device,
how to install and build, and how to contribute are in the
[wiki](https://github.com/calvingunther66/flipware/wiki).
For troubleshooting, start with the
[install guide](https://github.com/calvingunther66/Flipware/blob/dev/documentation/Install.md);
for questions, bug reports and feature requests, open an
[issue](https://github.com/calvingunther66/Flipware/issues/new/choose).

## Install

Install directly in your browser or over Bluetooth from
[flipware-fw.dev/update](https://flipware-fw.dev/update/), download the latest
release from the
[releases page](https://github.com/calvingunther66/Flipware/releases/latest), or
subscribe to the update channel at `https://flipware-fw.dev/firmware/directory.json`.
The full guide, with moving over from Momentum or the official firmware,
checking the download and going back, is
[documentation/Install.md](documentation/Install.md).

> <details><summary><code>Flipper Mobile App (iOS &amp; Android, Bluetooth)</code></summary><ul>
>   <li>Install the Flipper Mobile App and pair your Flipper Zero over Bluetooth</li>
>   <li>Open <a href="https://flipware-fw.dev/update/">flipware-fw.dev/update</a> or a GitHub release on your phone</li>
>   <li>Tap <code>Install via Flipper Mobile App</code> (or download the <code>.tgz</code> and use <code>Install from file</code> in the app)</li>
> </ul></details>

> <details><summary><code>qFlipper package (.tgz)</code></summary><ul>
>   <li>Download the .tgz from the latest release</li>
>   <li>Open <a href="https://flipperzero.one/update">qFlipper</a> and connect your Flipper</li>
>   <li>Click <code>Install from file</code>, select the .tgz and wait for the update to finish</li>
> </ul></details>

> <details><summary><code>Zipped archive (.zip)</code></summary><ul>
>   <li>Download the .zip from the latest release and extract it</li>
>   <li>Copy the extracted folder to <code>SD/update</code> on the Flipper</li>
>   <li>On the Flipper, press <code>Down</code> to open the file browser, open that folder and run <code>Update</code></li>
> </ul></details>

## Build it yourself

```bash
git clone --recursive --jobs 8 https://github.com/calvingunther66/Flipware.git
cd Flipware

# Flash over USB (Flipper connected, qFlipper closed)
./fbt flash_usb_full

# Build an update package (.tgz)
./fbt updater_package

# Build and launch one app
./fbt launch APPSRC=your_appid
```

Version tags use the `flpw-` prefix; untagged builds report `flpw-dev`.

## Credits

Flipware exists because of the people who built what it stands on:

- [Flipper Devices](https://github.com/flipperdevices/flipperzero-firmware), the Official Firmware
- [Unleashed](https://github.com/DarkFlippers/unleashed-firmware)
- [Momentum](https://github.com/Next-Flip/Momentum-Firmware) and Xtreme before it
- The authors of every bundled app, credited in each app's folder and license

## License

Flipware is free software under the [GNU General Public License v3.0](LICENSE),
the same license as the firmware it is based on. Bundled apps and libraries keep
their own licenses (MIT, BSD, Apache and others), found next to their code. The
STM32WB wireless stack in `lib/stm32wb_copro` is STMicroelectronics' binary under
its own license (SLA0044).
