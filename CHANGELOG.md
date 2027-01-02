# Changelog

All notable changes to Flipware. Each release gets its own section, newest
first. Changes that are merged but not yet in a release are under
[Unreleased](#unreleased).

Flipware started from Momentum `dev` at `33671b9` plus ports from Unleashed
(`unlshd-093` and `unlshd-094`). Momentum's own changelog from that point is kept
for reference in [documentation/upstream/MomentumChangelog.md](documentation/upstream/MomentumChangelog.md);
it is not part of Flipware's release notes.

**Adding a line:** put one line under Unreleased, in Added, Updated, Fixed or
Removed, with the PR number. Write it for someone who uses the firmware. Credit
the original author when the change is a port, for example
`UL: Add Doorbell32 protocol (by @author)`.

**Releasing:** rename `## Unreleased` to `## flpw-001 - YYYY-MM-DD` (use the
tag you are about to push), add a new empty `## Unreleased` above it, merge that,
then push the tag. Building the tag publishes the GitHub release by itself: the
update `.tgz` and `.zip`, the full `.dfu`, the SDK zip and `SHA256SUMS`, with this
section as the notes (`.github/workflows/release.yml`,
`.github/workflow_data/release.py`). A tag ending in `-rcN`, for example
`flpw-001-rc1`, is published as a pre-release and may be cut before the rename: it
uses its own section, then the final tag's section, then `## Unreleased`. A final
tag with no section of its own fails the release job.

## Unreleased

### Fixed
- Sub-GHz: with Bin RAW on, a signal with uneven pauses can no longer make the analysis read far outside of its buffer, and pauses over 328 ms are found (ported from Unleashed PR #1456 by mishamyte; #712)
- Sub-GHz: sending with too little memory left shows a message instead of rebooting the Flipper, and holding Back in Read now asks about unsaved signals like pressing it does. Bin RAW takes 1.5 KB less while receiving and 2 KB less while sending (#711)
- Loader: pressing OK while an app is loading no longer leaves the main menu running behind it. That took 8 KB, enough for Sub-GHz Read to say "Memory is FULL" with no signals
- Loader, VGM: Sub-GHz opens again after NFC or another app during which the VGM's link was made anew. What the link had allocated split the free memory, and Sub-GHz failed with "Not enough memory"
- CLI, RPC: opening the serial port or a remote session with too little memory left (Sub-GHz Read with Bin RAW on and a VGM attached, for example) is refused instead of rebooting the Flipper
- U2F / Passkeys: the app no longer reboots the Flipper with "out of memory" when a VGM is attached. The link to the VGM pauses while the app is open
- NFC, Sub-GHz: loading the library after using the other app takes about 5 seconds again. With Bluetooth on it could take a minute; Bluetooth advertising now pauses meanwhile
- Desktop: unlocking from an enrolled computer also works while the "Flipper crashed" message is shown
- 125 kHz RFID: an Indala224 card whose data has a single 1 in it is read
- Unit tests: the projector remote test opens the right file and knows all of its buttons, and the unit test firmware no longer starts all tests by itself at every boot. The RPC tests load again, and the storage and file browser tests no longer fail or crash the Flipper
- Sub-GHz: Read no longer crashes the Flipper when a signal comes in while a received signal or the settings are open, or after leaving Read by holding Back. What comes in meanwhile is in the list when you go back, and a full list keeps enough memory free to come back (#714)
- Sub-GHz: Revers RB2 remotes are decoded from the first frame or two. The decoder could take about 60 frames to line up with the signal (#687)
- Sub-GHz: a Marantec24 signal sent by a Flipper is decoded again, the pause between its frames was just outside of what the decoder took (#687)
- Unit tests: the Sub-GHz tests run again on a Flipper and in the emulator. They loaded every decoder bundle at once and ran out of memory; now they load one at a time (#687)
- Sub-GHz: opening a received signal, or leaving any other screen that owned the view being shown, no longer closes the whole app (#687)
- Sub-GHz: Read decodes everyday remotes again that had been left out for lack of memory since the decoders moved to the SD card. In the emulator all 36 AM remotes and weather stations recorded for the unit tests decode at 433.92 MHz, and all 7 at 315 MHz (#687, #694)
- Sub-GHz: the list of received signals no longer keeps pointers into a protocol bundle that may have been unloaded since (#687)
- GUI / Core Apps: `scene_manager_stop()` now clears `scene_id_stack` so repeated calls are idempotent, and closing GPIO, LF-RFID, Sub-GHz, Infrared, iButton, or NFC via CLI (`loader close`) or RPC now cleanly runs active scene teardown—including disabling the GPIO USB-UART bridge and freeing its state—without double `on_exit` calls on normal Back-button exit (ported from Unleashed `unlshd-098` PR #1290)
- NFC: fixed inverted Bip verification check, added sector-0 prechecks to Disney Infinity and Saflok plugins (preserving immutable static keys), stopped MIFARE Classic poller reads from retrying rejected sector keys per block or sending redundant HALTs, and added RF field reset recovery on transient ISO 14443-3A activation errors before reporting card lost (ported from Unleashed `unlshd-098` PR #1257, #1258, #1261)
- NFC: scaled ISO14443-A listener TXE wait timeout by frame time-on-air plus 10 ms and expanded ISO14443-3A listener TX and NFC Emu Trace frame buffers to 258 bytes so 64-page Ultralight `FAST_READ` replies transmit and trace without timeouts or crashes (ported from Unleashed PR #1313)
- NFC / PPK: fixed a double-free and memory leak in `ppk_parse` when parsing dual-ticket SevPPK, SZPPK, and SKPPK cards
- 125 kHz RFID: bounded the raw file header `max_buffer_size` allocation to 16 KiB (and rejected zero-sized headers) in `lfrfid_raw_file_read_header` and `lfrfid_raw_file_write_header`, preventing crashes when emulating or analyzing crafted `.ask.raw` / `.psk.raw` files
- NFC: added null and bounds guards to the Opal, Myki, ITSO, SmartRider, and SLIX NDEF supported-card parsers so incomplete DESFire reads, unnamed SmartRider concession tokens, and empty or truncated SLIX tags fail safely or display `"Unknown"` instead of crashing (ported from Official Firmware #4547 / #4548 and Unleashed `unlshd-098`)
- Sub-GHz / BinRAW: reject oversized or empty BinRAW upload payloads without crashing, preserve the 2560-entry encoder upload capacity across repeated loads, and free the 10 KB BinRAW capture buffers whenever BinRAW is disabled in Read Config (ported from Official Firmware #4555 and Unleashed #1352; API 88.4 -> 88.5)
- Sub-GHz: Signal Settings now rolls back Frequency, Modulation, and Counter Mode edits with an error popup when SD save or reload fails, shows the region restriction dialog instead of appending `!` on blocked frequencies, displays `Custom` for custom presets not in `SubGhzSetting`, and the saved-signal menu hides `Compare with...` for RAW captures
- GUI / Core Apps: `scene_manager_stop()` now clears `scene_id_stack` so repeated calls are idempotent, and closing GPIO, LF-RFID, Sub-GHz, Infrared, iButton, or NFC via CLI (`loader close`) or RPC now cleanly runs active scene teardown—including disabling the GPIO USB-UART bridge and freeing its state—without double `on_exit` calls on normal Back-button exit (ported from Unleashed `unlshd-098` PR #1290)
- NFC: fixed inverted Bip verification check, added sector-0 prechecks to Disney Infinity and Saflok plugins (preserving immutable static keys), stopped MIFARE Classic poller reads from retrying rejected sector keys per block or sending redundant HALTs, and added RF field reset recovery on transient ISO 14443-3A activation errors before reporting card lost (ported from Unleashed `unlshd-098` PR #1257, #1258, #1261)
- NFC / FeliCa: hardened the FeliCa poller against malformed or truncated Polling, Read Without Encryption, and Write Without Encryption responses by validating frame length, response code, and `block_count` before dereferencing fields or copying block data
- NFC: hardened the NDEF supported-card parser against stack overflow from nested SmartPoster tags by enforcing exact record type lengths and a SmartPoster recursion depth limit
- Website `/update/` and `/cli/`: keep Connect and Disconnect buttons keyboard-focusable with `aria-disabled="true"` and `aria-busy="true"` during pending Web Serial handshakes and teardowns instead of dropping focus to `document.body`
- NFC: emulated ISO14443-3A, ISO14443-4A, MIFARE Classic, MIFARE Ultralight, and DESFire cards now enter hardware HALT (Sleep) state on HLTA and `S(DESELECT)` so they ignore REQA until WUPA, and 7-byte UID ISO14443-4A / DESFire emulation defaults to genuine-NXP CL1 SAK `0x24` with additive configurable CL1 SAK APIs (ported from Official Firmware #4522 / #4545 and Unleashed `unlshd-098`)
- Desktop: signing in from an enrolled computer now unlocks the Flipper while the first-boot slideshow is showing after an update, instead of reporting success and staying locked (#573)
- Sub-GHz: Signal Settings now saves Edit Button changes to disk for static protocols and opens safely on static and RAW `.sub` files (ported from Unleashed `unlshd-096`)
- NFC: hardened Type 4 Tag emulation `UPDATE BINARY` handling against partial NLEN header writes, zero-length writes, oversized NLEN allocations, and writes to read-only tags
- NFC / EMV: hardened the EMV TLV parser against malformed cards by validating all TLV offsets, lengths, recursion depth, destination buffer capacities, PDOL lengths, AFL alignment, and transaction log counts instead of overflowing buffers or crashing
- Archive: the delete confirmation screen now shows long filenames in full across a 128x52 text box above the Cancel and Delete buttons with ellipsis overflow, and safely returns if the selected entry is unavailable (ported from Unleashed Firmware)
- 125 kHz RFID: the app no longer crashes with a BusFault while "Loading 125 kHz RFID library..." is on screen; the library is now written to internal flash with regular double-word writes instead of fast row programming, which is only safe from RAM (#405)
- Releases: the dev release publishes again; its app catalog step no longer fails, and apps built with uFBT against a Flipware SDK no longer stop with a missing `nfc_app_api_table_i.h` (#353)
- Build: `./fbt updater_package fap_dist` no longer fails at random with `debug_elf/..._d.elf: No such file or directory`, and no longer drops apps from `dist/` (#518)
- Mac sign-in tool: a timed unlock grant now lasts its full time instead of stopping after about 10 minutes; run `flipware-auth enroll-grant` once first (#213)
- Bluetooth: fixed a pairing reboot ("MPU fault, possibly stack overflow") caused by LTO inlining STM32WPAN HCI command buffers into the BLE event handler and low stack headroom in the BT service (#178)
- NFC, 125 kHz RFID and Sub-GHz: a build could end up with library files that the firmware refused as damaged, depending on where the linker put them in RAM. The address is now fixed to what they need, and the build stops if it is not (#694)
- NFC: closing the first app that needs a flash slot no longer leaves a small block in the middle of the heap, which split the free memory for the next app (#694)
- Unit tests: the NFC tests load again, four functions they use were missing from the table of the test firmware (#694)
- Sub-GHz: `subghz decode_raw` on the USB CLI no longer reboots the Flipper with "out of memory" (#214)

### Updated
- Sub-GHz: all 72 protocols from the SD card bundles now run from flash together with the Sub-GHz library, so Read has every decoder for the current modulation at once and their code takes no RAM (#694)
- Sub-GHz: the app is simpler and smaller now that its decoders run from flash. The second, receive-only set of bundle files and the loading order by frequency band are gone (#695)
- Sub-GHz: the Sub-GHz library is now loaded into internal flash when it is first needed and shares that place with NFC, which frees about 61 KB of flash. Going from an NFC app to a Sub-GHz app or back shows a short loading screen (#691)
- Sub-GHz: the app and its bundles are built without long calls, which leaves about 4 KB more RAM while the app is open (#687)
- Build: every pull request now runs two more emulator checks, `ram` (free heap in the big apps and Sub-GHz Read with a phone connected) and `subghz` (Read decodes recorded remotes and sends one back) (#687)
- NFC: the NFC library is now loaded from the SD card into internal flash when it is first needed, like 125 kHz RFID, which frees flash for new features. Loads survive a power loss, are counted against flash wear, and an app says why its library can't be loaded (#686)
- CLI: `vgm` is loaded from the SD card, which frees about 1.4 KB of internal flash (#51)
- NFC: deduplicated MIFARE Classic sector keys in memory and filtered them against the user dictionary in a single sequential scan during key import, reducing worst-case 4K imports from 81 SD scans to at most 2 and skipping dictionary open when no keys are present
- Sub-GHz: extracted shared Somfy RTS CRC, rolling counter, frame packing, Manchester upload, decoder state machine, and remote parsing helpers from `somfy_keytis.c` and `somfy_telis.c` into `lib/subghz/protocols/somfy_common.{h,c}` (also validating CRC on the newly decoded Keytis frame)
- Storage: gated `/int` directory checks on folder-creating commands and cached verified `/ext/.int` and `/ext/apps_data/<appid>` existence per SD mount (with automatic invalidation on unmount, remount, format, remove, and rename), eliminating redundant FatFs `f_stat` SPI lookups on repeated `/int` and `/data` operations
- Sub-GHz: duplicate removal in Receive history now uses hash-set deduplication with single-pass compaction (with a low-heap fallback), eliminating UI stalls on large histories and fixing an iterator invalidation bug during removal
- GUI: gated `VariableItemList` lookup and `Widget` input redraw commits on actual state changes so read-only lookups and unconsumed inputs no longer trigger redundant full-screen redraws
- GUI: eliminated per-frame suffix copies and routine heap allocations in `elements_multiline_text_aligned` using bounded UTF-8 width measurement (`canvas_string_width_n`), single-pass `AlignTop` layout, and a 64-byte stack buffer with reusable fallback
- Build: `./fbt updater_package` warns when `SKIP_EXTERNAL` is set, because installing a package without the bundled apps removes the previous package's apps and their folders (such as `apps/GPIO/ESP`) from the SD card; `documentation/Install.md` says the same
- The JavaScript engine (mJS, about 41 KB) is back in the firmware, with its 77 `mjs_*` functions exported again, so native apps built for API 87.x that call them (for example Fast JS) load again. JS Runner and the `js` command no longer carry their own copy, which should also free about 41 KB of RAM while a script runs. API 88.2 -> 88.3 (only adds exports). Reverses the mJS half of #119; the Infrared icons stay in the Infrared app.

### Added
- VGM: Bad KB can type through the Video Game Module's own USB-C port (connection "VGM"), and the new [VGM] USB Remote app has all screens of the USB remote for it. The Flipper's own USB port and Bluetooth stay free meanwhile, so the CLI or qFlipper keeps running. Needs Flipware's VGM firmware (#55)
- USB, Bluetooth and VGM Remote: Air Mouse, a pointer that follows the Flipper's movement with the motion sensor of the Video Game Module (#55)
- Apps: VGM Bench (Apps > GPIO) makes a logic analyzer, scope and signal generator of the Video Game Module: up to 11 channels at up to 126 MHz (63 MHz when they are far apart) with triggers, zoom, cursors and frequency readout, UART, I2C, SPI and 1-Wire decoders as plugins on the SD card, VCD export, a two-channel scope, and PWM, UART, I2C, SPI and replay outputs, plus the pins live on HDMI and in the USB viewer with the Flipper as the remote control. `vgm la` is a quick check on the CLI. 3.3 V signals only; needs Flipware's VGM firmware (#688)
- VGM: `vgm speed` times each job that the Flipper can also do itself (CRC-32, compression, decompression, SHA-256) on both sides, and says which one is quicker (#56)
- VGM: PWM, I2C, SPI and a UART on the Video Game Module's breakout pins, from the `vgm` command (`vgm i2c 16 17 scan`), from JavaScript (`vgm.i2c()`, `vgm.spi()`, `vgm.uart()`, `vgm.pwm()`, plus several pins at once and pin edges), and in GPIO > Video Game Module, which shows and sets all pins, scans for I2C devices and says when the module's firmware should be updated. Needs Flipware's VGM firmware (#52)
- VGM: the Flipper and the Video Game Module speak version 2 of the coprocessor protocol: jobs and results move several chunks at a time instead of waiting for each one, and the module can report events such as pin edges on its own (`vgm gpio <pin> watch`). `vgm info` shows the link and says when the module's firmware is too old (#51)
- VGM: the Flipper no longer loses the Video Game Module while an app or command keeps it busy, such as `vgm la` with a big capture, or while it writes to its flash: the link gets its share of the time as long as there are jobs or events, and the module sends no more at once than the Flipper can always take (#51)
- VGM: `scripts/vgm_display.py` shows and drives the Video Game Module desktop in a window on Linux, macOS, and Windows, and takes screenshots or sends input from a script; both viewers now also send typed text, long presses with Shift, and the middle and right mouse button to VGM firmware that takes them (#684)
- GUI: number screens, such as Sub-GHz frequency or RFID card numbers, take typed digits, minus, Backspace, and Enter from a keyboard over RPC, as text and hex screens already did (#689)
- Website `/apps/`: enumerate all `/ext/apps/*/` subdirectories over USB RPC to list sideloaded and third-party `.fap` binaries with an Unlisted badge, SD path, Open on Flipper, and Uninstall controls, and keep the Installed view working when the online catalog is unavailable or in GitHub fallback mode
- NFC: added `Emu Trace` (`OFF`, `ON`, `+Parity`) in `NFC > Debug` (converted to a settings list) with a bounded RAM ring buffer, HAL capture of unanswered reader frames (`40(7)` magic probes, `HALT`, `REQA` to a halted card) and raw RX/TX parity bits, exporting Proxmark3-compatible `.trace` files to `nfc/traces` on emulation exit (#567)
- Sub-GHz: manual frequency entry in Read and Read RAW Config (when Debug mode is enabled and Hopping is off) and Frequency/Modulation editing in Signal Settings for saved and RAW `.sub` files (ported from Unleashed `unlshd-098`)
- NFC: added a persistent NFC Settings menu with configurable MIFARE Classic emulation PRNG modes (Hard, Weak, Static, and Static Encrypted) and non-default PRNG indicators across standard emulation, Extract MFC Keys, and companion RPC emulation (API 88.3 -> 88.4)
- Website Pulse Plotter: added offline timing analyzer (`pulse-analyzer.js`) and collapsible Timing Diagnostics & RfRaw panel with tolerance-binned pulse/gap/period/timing histograms, DC bias skew readout, modulation breakdown, and one-click `AAB1`/`AAB0` RfRaw copy buttons
- Main menu: five more styles, `Grid`, `Macintosh`, `3D`, `Terminal` and `Eurocorp`, as SD card plugins in `Flipware > Interface > Mainmenu > Menu Style` (names from RogueMaster, drawn for Flipware). A new emulator check opens the menu in every style (`documentation/MenuStylePlugins.md`, #692)
- 125 kHz RFID / Archive: saved `.t5577` T5577 dumps in `/ext/lfrfid/` now appear alongside `.rfid` files in the Archive RFID LF tab, can be favorited, and launch directly into the T5577 dump viewer with a Write action and clean Back exit (parity with Unleashed PR #1188)
- BadUSB / HID: raised USB and BLE HID keyboard logical and usage maximum from 101 to 231 (16-bit descriptor items) so international keycodes above 101 work on host OSes, and bundled the Japanese (`jp-JP`) BadUSB keyboard layout with `jp`/`ja`/`ja-JP` aliases (ported from Official firmware `9148d50c`)
- Sub-GHz: dedicated Signal Info view with Up/Down signal cycling, `idx/total` header, 1-based numbered Read list timestamps, and automatic Read preset restoration on return from Signal Info
- Host sign-in: CI now builds and publishes prebuilt `flipware-auth` desktop binaries for macOS (Universal), Windows (64-bit), and Linux (x86_64, with bundled `70-flipware-hostauth.rules` udev rules) in every release and `SHA256SUMS`; added `watch`, `grant`, and `revoke-grant` parity to `scripts/hostauth-fido2` and direct OS download cards on `/releases/`
- CLI: `screen` prints the 128x64 display as half-block characters over USB serial, and `screen -s` streams it; pair it with `input send` to drive menus (`documentation/AsciiScreen.md`)
- Flash module slots (Phases 1–2): moved `lib/lfrfid` out of resident flash into an on-demand 36 KiB XIP flash slot (`0x080CE000..0x080D7000`, `lfrfid.slot` loaded from `/ext/apps_data/slots/lfrfid.slot`) with zero `.data`/`.bss` RAM overhead, power-loss-safe flash programming, preserved API 88.1 symbols, and a bundled-app multi-library import audit (`scripts/audit_slot_imports.py`, `documentation/ModuleSlots.md`, Part of #106)
- U2F: FIDO2/CTAP2.0 passkeys (`makeCredential`, `getAssertion`, `getNextAssertion`, `clientPIN` P1/P2, `credProtect`, `hmac-secret`, Passkeys/PIN/Reset/About UI) while keeping legacy U2F keys working over both CTAP1 and CTAP2 (`documentation/Passkeys.md`, #172)
- U2F: Harden passkey store with whole-record enclave encryption, opaque filenames, `/int` + RTC anti-rollback, Desktop PIN lock enforcement, 8-wrong-PIN permanent lockout, and `Always UV` option (`documentation/PasskeySecurity.md`, #184)
- U2F: Upgrade passkeys to CTAP2.1 (`FIDO_2_1`, `credentialManagement`, `authenticatorConfig`) and add an on-device D-pad Built-in UV PIN with a separate lockout counter (`documentation/Passkeys.md`, #174)
- Website: install Flipware from the browser at flipware-fw.dev/update (Web Serial, Chromium browsers), plus releases, docs and FAQ pages (#175)
- Passkeys: ZeroFIDO (FIDO2 security key over USB) is bundled as an SD-card app, with its own keys separate from the U2F app. Read `documentation/Passkeys.md` first; keep a backup sign-in method (#171)

### Updated
- Sub-GHz: moved 43 built-in protocols (`CAME`, `Nice FLO`, `Princeton`, `GateTX`, `Linear`, `Ansonic`, `Holtek_HT12X`, and others) from firmware flash into SD card plugins (`apps_assets/subghz/plugins`) and added `subghz_environment_load_plugins()` so CLI, JS, Add Manually, and unit tests still load them, freeing ~47.7 KB of firmware flash (API 88.1 → 88.2). Design: `documentation/SubGhzPlugins.md` (#47, #176)
- Main menu: moved the 8 non-List menu styles (`Wii`, `DSi`, `PS4`, `Vertical`, `C64`, `Compact`, `MNTM`, `CoverFlow`) into SD card `.fal` plugins loaded only while the menu is open (saving ~2.2 KB of internal flash), keeping `List` resident as a fallback when no SD card is present or a plugin fails to load (#125)

### Fixed
- Sub-GHz, Desktop, and Loader: lazy-loaded Sub-GHz views, fixed frozen animation frame buffer sizing, tightened plugin/keystore/history heap reserves, and extended loader/ELF out-of-memory launch guards so Sub-GHz Read keeps >= 10 KiB free heap with RPC connected (#49).

## flpw-002 - YYYY-MM-DD

Flipware's second release: independent of upstream, about 65 KB more free flash, and the
last of the first release's quality work.
- **More room:** link-time optimization, mJS moved into the JS Runner app and the Infrared
  icons moved into the Infrared app free about 65 KB of flash; Sub-GHz opens with more
  free RAM.
- **Sub-GHz decoders are back** as plugins on the SD card, at no firmware flash cost.
- **Fixes:** memory-safety and firmware bug fixes, many found by the FlipperEmu emulator,
  which now boots every build in CI.
- **App developers:** the API is now 88.x. A native app built for 87.x that calls `mjs_*`
  functions or uses an Infrared button icon must be rebuilt (see Updated below).
- Install with the update package (`.tgz`) or qFlipper, as in `documentation/Install.md`.
  Your settings and SD card are kept.

### Added
- Sub-GHz: the weather station (25 protocols), Schrader TPMS, POCSAG pager, X10 and Hormann BiSecur decoders are back, as plugins on the SD card (`apps_assets/subghz/plugins`) that the Sub-GHz app loads for the modulation in use. They cost no firmware flash. Design and how to add a protocol: `documentation/SubGhzPlugins.md` (#47)
- Install guide (`documentation/Install.md`): qFlipper, SD card, moving over from Momentum and from the official firmware, what an update changes, recovery; and `documentation/ReleaseChecklist.md`, the release candidate and device pass every release goes through (#44)
- Build: host tests for the host sign-in code, the 125 kHz RFID Add Manually formats, Sub-GHz capture compare and release notes now run in CI on every pull request, and locally with `./fbt test_host` (#40)
- Build size report shows flash by library and directory, and the biggest object files, from the linker map (`scripts/linkmap.py`); CI keeps the map for 14 days (#114)

### Updated
- Compact builds use link-time optimization, which frees about 15 KB of flash; `./fbt LTO=0` turns it off. See `documentation/LinkTimeOptimization.md` (#115)
- Flipware no longer follows Momentum or any other upstream: `documentation/UpstreamSync.md` is now a short independence note (last synced point, how to port a fix by hand), and the ReadMe, contributing guide, security policy and roadmap say so (#45)
- Firmware bug burndown, second pass (roadmap 1.5): the NFC shell's `dump` of an EMV card no longer restarts the Flipper (it dumps the card's ISO14443-4A layer and says so, FW-05), and pressing Back in JS Runner's file browser no longer can crash it (#138). The rest of the deferred list in `documentation/FirmwareBugTriage.md` keeps its reasons (#42)
- Website: a Download button for the latest release and a link to the install guide (#44)
- Docs: step-by-step hardware test runbook for host sign-in, `documentation/HostAuthHardwareTest.md` (#99)
- Host sign-in has been tested on a real Flipper from macOS and from Windows or Linux (enrol, Touch ID unlock, revoke, back-off, grants, updates and rollback); the "untested" notes are gone from the docs and both tools. Crash recovery during a key-file write is still untested (#43)
- CI: every Build now boots the firmware in the FlipperEmu emulator and runs its checks: boot and radios, an update install, the VGM coprocessor, BLE pairing, the serial ports, the PIN lock and regression checks for the firmware bugs fixed here (FW-01, FW-02, FW-06). A pull request that breaks one of them turns red, with the device's logs and screenshots attached (#97)
- CI: every Build writes a flash and RAM report (image size, free flash below the radio stack, `.data` and `.bss`, change against `dev`, symbols that grew most) as a job summary and a pull request comment, and fails when free flash drops below the budget or a PR grows the image by more than 512 bytes without the `flash-budget` label (#96)
- Unit tests: the `unit_tests` firmware builds again; the JS unit tests now carry their own copy of the JS runtime, which left the firmware in #119, and a new CI job builds it on every pull request and uploads it for on-device runs (#41)
- Releases: pushing a `flpw-NNN` tag publishes the GitHub release by itself, with the update `.tgz` and `.zip`, the full `.dfu`, the SDK zip, `SHA256SUMS` and the changelog section as notes; `-rcN` tags are pre-releases (#94)
- The JavaScript engine (mJS, about 41 KB) moved out of the firmware into the JS Runner app and the `js` CLI command, which frees 41 KB of flash. JS scripts and JS modules work as before. **API 87.4 → 88.0:** the 77 `mjs_*` functions are no longer exported by the firmware, so a native app built for 87.x that calls them must be rebuilt (apps that don't call them are only affected by the version number). (#119)
- The 94 Infrared remote button icons are no longer exported by the firmware; the Infrared app links them itself. This frees 9.3 KB of flash with no change to what the app shows. Asset packs cannot override these icons any more, and no shipped pack does. Same API 88.0 break as above: a native app that uses one of these icons must link `fap_libs=["assets"]`. (#119)
- Build: the free-flash floor in the size report is now 8 KiB (two flash pages) instead of 512 bytes, so the firmware always keeps a whole free page; dev has about 65 KiB free after Stage 2's flash work (#102)

### Fixed
- Sub-GHz: more free RAM. The receive worker's thread and sample buffer (now 8 KB instead of 16 KB) BinRAW's 10 KB capture buffers and the 9 KB KeeLoq keystores are allocated when you start receiving or when a decoder first needs them (needs 12 KB free), not when the app opens, so a phone or qFlipper session no longer runs the Flipper out of memory just from opening Sub-GHz; with "Delete Old Signals on Full Memory" on, old captures are deleted while 8 KB is still free instead of 4 KB (#137)
- Memory safety fixes from Unleashed and RogueMaster: long text in on-screen keyboards (over 255 characters) no longer overruns the stack while drawing; the infrared decoder checks its timing buffer before writing instead of after; RAW infrared signals with no timings or too many are refused instead of crashing, and a failed set no longer leaves the old signal freed; the infrared CLI stops a running brute force before freeing it; BadUSB `MOUSEMOVE` and `MOUSESCROLL` reject a missing value; Bluetooth pairing keys are loaded only after the key storage callback is set, and survive a radio stack restart. New host tests fuzz every infrared decoder and the keyboard drawing under AddressSanitizer (#123)
- Firmware bug burndown (roadmap 1.5, `documentation/FirmwareBugTriage.md`): an RPC request with no path no longer restarts the Flipper; the NFC shell's `dump` of an ISO14443-3B card no longer freezes it, and `dump -k` of an Ultralight C uses the key you gave; the NFC shell's `scanner` no longer restarts on a Type 4 Tag, an EMV card or an NTAG4xx (its `dump` of an EMV card still can, FW-05); reading an ST25TB card of an unknown kind is refused instead of restarting; closing the NFC app while it reads, scans or emulates no longer restarts the Flipper; the desktop no longer restarts when its slideshow is drawn too early after an update; a lost thread flag no longer freezes an NFC read; the USB-UART bridge keeps its second port; DESFire record files are dumped; a 32-bit Radio Key card is emulated with its own facility code; Sub-GHz transmit right after infrared transmit no longer loses its start; the ISO14443A listener works after ISO15693 emulation; `crypto encrypt` no longer encrypts leftover memory; the Bluetooth serial status is four bytes of its own; the JavaScript serial module sends its last two bytes (#101)
- Sub-GHz external CC1101 module: a genuine module is detected again (the check read the part number, which is 0 on a real CC1101, the same as nothing plugged in); pulling the module out while it is in use logs an error instead of restarting the Flipper, and a module that stops answering no longer hangs a frequency change until the watchdog resets; the E07 amplifier is switched off before the radio changes state and only switched on once the chip is really transmitting; JavaScript `subghz.isExternal()` returns true when the external module is in use; the CC1101 driver's intermediate-frequency setter writes the IF register instead of the frequency offset (nothing in the firmware calls it yet) (#124)

## flpw-001 - 2026-11-26

The first Flipware release: everything since the fork from Momentum.

### Added
- Video Game Module (VGM):
  - Coprocessor offload: the Flipper can hand compute jobs to the VGM's RP2040 over the expansion link, with automatic local fallback when no module is attached or a job fails. `storage crc32 <path>` is the demo job. The link is slower than the Flipper's own CPU for per-byte work, so it only pays off for jobs with a small request and a lot of computing (#1)
  - GPIO expander task for the VGM breakout, with a `vgm` CLI command and JS bindings (#2)
- Desktop: unlock the PIN lock over USB with a device-bound passkey (Mac Secure Enclave with Touch ID, Windows Hello or a FIDO2 key). The PIN keeps working. Design, limits and what still needs hardware testing: `documentation/HostAuth.md` (#13)
- Desktop: new setting "Allow Module RPC While Locked" (Interface > Lockscreen), off by default (#85)
- Power settings: battery health detail page (#2)
- NFC:
  - Hotel key cards (Onity, VingCard) show a "Hotel Key Card" page naming the lock system (based on the official firmware 1.5.1 `hotels` parser) (#9)
  - Texkom intercom keys TK13, TK15, TK17 and MMBIT: read, save, emulate, Add Manually for TK13, TK17 and MMBIT (UL: by @mishamyte) (#17)
- RFID 125 kHz: Add Manually by facility code and card number for EM4100 (and EM4100/32, EM4100/16), H10301, AWID, ioProx XSF, Pyramid, Gallagher and the HID Generic formats; Read and Saved screens show the decoded FC and card number for the added HID formats (UL unlshd-094) (#10)
- iButton and RFID: Settings > Write Targets chooses which blank chips a write may try (RW1990.1, RW1990.2, TM2004, TM01x for iButton; T5577, EM4305 for RFID). The CLI follows the same setting (#19)
- Infrared: save the working signal from a universal remote, as a new remote or added to an existing one (UL unlshd-093) (#11)
- Sub-GHz:
  - Compare two saved captures bit by bit (Saved signal > Compare with...) (#18)
  - Doorbell32 and KeyFinder2 protocols; Genius remotes read and resend as Genius instead of Faac SLH (UL unlshd-094) (#22)
  - Apps: Seed Capturer collects Fix and Hop pairs from FAAC SLH, Genius and Erreka remotes, receive-only (UL unlshd-094, original app by @xMasterX) (#21)
- Project: `ROADMAP.md` (#24), `CONTRIBUTING.md`, `SECURITY.md`, `CODEOWNERS` (#87), a project wiki linked from the ReadMe (#83), and this changelog (#36)

### Updated
- Boot screen and updater screen say Flipware instead of Momentum (#20)
- Passport screen says FLPW·ID instead of MNTM·ID (#86)
- ReadMe, website and docs say what the code does: the VGM desktop and USB display stream are labelled preview, and menu paths say Flipware (#86)
- Performance: faster SD access, app folders load in about half the time (171-app Games folder: 0.75 s to 0.32 s), fewer UI freezes, and lower peak RAM when loading large apps (#12)
- NFC: the extra screens of each protocol (MIFARE Classic dictionary attack, Ultralight C unlock, SLIX unlock, FeliCa, DESFire and EMV more-info and others) load only while that protocol is in use, shrinking the NFC app's code by about 48% (RogueMaster PR 1073, by Mykhailo Shevchuk) (#23)
- Build: official-firmware API version mismatch is a warning, not a failure (#15); each PR commit runs one Build and one Lint, Build writes the DFU size and free flash to the job summary, and the toolchain is cached (#84)

### Fixed
- Security: while the PIN lock is on, an expansion module could open an RPC session and unlock the Flipper. A locked session now only gets screen mirroring and lock status, and `DesktopUnlockRequest` is refused for it (#85)
- Fix 22 real bugs from code scanning: an EMV card could make the reader read past its buffer, an NFC tag could hang the vCard parser, a JS array of more than 255 elements hung the Flipper, plus smaller overflow and NULL-write fixes in FeliCa, mJS, Sub-GHz, the message queue and exFAT size checks (#16)
- Stability: a full USB event queue during a CLI command no longer reboots the device, `storage read_chunks` stops when the host disconnects, loader launch failures report an error instead of rebooting, plus three memory leaks (#12)
- SD: I/O error retries no longer power-cycle the 3.3V rail while an expansion module is attached (#2)
- RFID: writing a protocol that no enabled chip can carry shows a message instead of looping forever (#19)
- RFID: Pyramid parity check no longer reads past its buffer (#10)
- Repository: stop tracking a Wrangler cache file that held Cloudflare account details, and ignore `.wrangler/` (#8)

### Removed
- Momentum's instructions telling AI coding assistants to refuse work on the repository (`AGENTS.md`, `.cursor/rules/momentum.mdc`, `.github/copilot-instructions.md`) (#2, #14)
- Upstream funding links and donation text (`.github/FUNDING.yml`, the Support block in the release notes template) (#87)
- Momentum's Webhook workflow, which failed on every push (#15)
- Momentum's changelog, moved to `documentation/upstream/MomentumChangelog.md` (#36)
