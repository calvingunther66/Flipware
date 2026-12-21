{PRERELEASE_NOTE}## ⬇️ Download
>### [📱 Install on Mobile (Bluetooth) / Flipper Lab](https://lab.flipper.net/?url=https%3A%2F%2Fflipware-fw.dev%2Fapi%2Fdownload%2F{VERSION_TAG}%2Fflipper-z-f7-update-{VERSION_TAG}.tgz&channel={CHANNEL}&version={VERSION_TAG})

>### [🐬 qFlipper package (.tgz)](https://github.com/calvingunther66/Flipware/releases/download/{VERSION_TAG}/flipper-z-f7-update-{VERSION_TAG}.tgz)

>### [📦 Zipped archive (.zip)](https://github.com/calvingunther66/Flipware/releases/download/{VERSION_TAG}/flipper-z-f7-update-{VERSION_TAG}.zip)

Other files in this release:
- [`flipware-vgm-{VERSION_TAG}.uf2`](https://github.com/calvingunther66/Flipware/releases/download/{VERSION_TAG}/flipware-vgm-{VERSION_TAG}.uf2): matching Flipware Video Game Module firmware (`.uf2`) for desktop HDMI/USB streaming and coprocessor offload
- [`flipper-z-f7-full-{VERSION_TAG}.dfu`](https://github.com/calvingunther66/Flipware/releases/download/{VERSION_TAG}/flipper-z-f7-full-{VERSION_TAG}.dfu): the whole firmware as one DFU image, for flashing in DFU mode (recovery)
- [`flipper-z-f7-sdk-{VERSION_TAG}.zip`](https://github.com/calvingunther66/Flipware/releases/download/{VERSION_TAG}/flipper-z-f7-sdk-{VERSION_TAG}.zip): the SDK for building apps against this release
- Host sign-in desktop CLI (`flipware-auth`):
  - [`flipware-auth-macos.tar.gz`](https://github.com/calvingunther66/Flipware/releases/download/{VERSION_TAG}/flipware-auth-macos.tar.gz): macOS universal binary (Touch ID, `watch`, timed `grant`)
  - [`flipware-auth-windows.zip`](https://github.com/calvingunther66/Flipware/releases/download/{VERSION_TAG}/flipware-auth-windows.zip): Windows 64-bit standalone executable (Windows Hello, `watch`, timed `grant`)
  - [`flipware-auth-linux.tar.gz`](https://github.com/calvingunther66/Flipware/releases/download/{VERSION_TAG}/flipware-auth-linux.tar.gz): Linux x86_64 standalone executable + `70-flipware-hostauth.rules` udev rules (FIDO2 USB key, `watch`, timed `grant`)
- [`SHA256SUMS`](https://github.com/calvingunther66/Flipware/releases/download/{VERSION_TAG}/SHA256SUMS): checksums of all the files above. Check integrity with `sha256sum --check --ignore-missing SHA256SUMS` and verify official CI build provenance with `gh attestation verify <file> --owner calvingunther66`

Not sure how to install, or switching from another firmware? See the [install guide](https://github.com/calvingunther66/Flipware/blob/{VERSION_TAG}/documentation/Install.md). Questions or problems: [open an issue](https://github.com/calvingunther66/Flipware/issues/new/choose).

## 🚀 Changelog
{CHANGELOG}
