# Flash Module Slots (Phase 1–2 Spike & Bundled-App Audit)

This document summarizes the Phase 1–2 architecture, bundled-app multi-library audit, measured sizes, FlipperEmu test results, and Go/No-Go recommendation for **Issue #106** (`[2.6] Flash: module slots that swap the big libraries in place`).

## 1. Architecture Overview

Large protocol libraries (`lfrfid`, and in future phases `subghz`, `nfc`) can be excluded from resident firmware flash and compiled as position-fixed Execute-In-Place (XIP) `.slot` images stored on the SD card (`/ext/apps_data/slots/lfrfid.slot`). On first symbol resolution for a slotted library, the firmware dynamically validates and programs the slot image into a dedicated internal flash window, then resolves API calls directly to the flash slot addresses without copying code or `.rodata` to RAM.

### Flash Layout & `/int` Safety

- Flipware already virtualizes `/int` to `/ext/.int` on the SD card (`applications/services/storage/storage_processing.c`), so there is no internal LittleFS partition competing for internal flash pages.
- `targets/f7/stm32wb55xx_flash.ld` reserves **9 × 4 KiB pages (`36,864 B` / `36.00 KiB`)** directly below the CPU2 coprocessor firewall (`SFSA * 4096 = 0x080D7000`):
  - Slot window: `0x080CE000 .. 0x080D7000` (`__module_slot_start__ .. __module_slot_end__`)
  - Firmware flash cap enforced at link time: `ASSERT(__free_flash_start__ <= __module_slot_start__, ...)`
- `targets/f7/furi_hal/furi_hal_flash.c` clamps `furi_hal_flash_get_free_end_address()` to `0x080CE000` in normal firmware builds (`#ifndef FURI_RAM_EXEC`), preventing any runtime flash boundary check from overlapping the slot while preserving updater radio-stack flashing (`FURI_RAM_EXEC`).
- `scripts/size_report.py` reads `__module_slot_start__` / `__module_slot_end__` and `slots/*.slot` to report `Free flash below module slot`, `Module slot reserved`, and per-slot utilization vs capacity.

### Zero Mutable Globals (0 B RAM)

- Static mutable state in `lib/lfrfid` was audited: `lib/lfrfid/protocols/protocol_nexwatch.c` held the only mutable static table (`magic_items[]` with scratch field `.chk`), which was removed so `magic_items[]` is `static const`.
- `targets/f7/module_slot.ld` enforces zero `.data`, zero `.bss`, and zero `.init_array` at link time:
  - `ASSERT(SIZEOF(.data) == 0, ...)`
  - `ASSERT(SIZEOF(.bss) == 0, ...)`
  - `ASSERT(SIZEOF(.init_array) == 0, ...)`
- Result: XIP execution from flash consumes **0 bytes of RAM** for library `.data`/`.bss`.

### Slot Binary ABI (`ModuleSlotHeader`)

Defined in `lib/flipper_application/module_slots/module_slot_i.h`:

| Field | Type | Description |
|---|---|---|
| `magic` | `uint32_t` | `0x4C534C46` (`"FLSL"`, little-endian) |
| `abi_version` | `uint16_t` | `1` |
| `slot_id` | `uint16_t` | `ModuleSlotIdLfRfid = 1` |
| `image_size` | `uint32_t` | Total `.slot` image bytes (`header + entries + .text/.rodata`) |
| `payload_crc32` | `uint32_t` | CRC-32 of bytes `[24 .. image_size)` (symbol table + code + `.rodata`) |
| `fw_build_id` | `uint32_t` | CRC-32 of resident `firmware_api_table` `[cbegin .. cend)` |
| `symbol_count` | `uint32_t` | Number of sorted `struct sym_entry { hash, address }` records |

Immediately following the 24-byte header is `struct sym_entry entries[symbol_count]` sorted by `hash` for `O(log N)` binary search, followed by `.text` and `.rodata` linked at VMA `0x080CE000` against `firmware.elf` (`-Wl,--just-symbols=...`). All firmware functions called by `lib/lfrfid` are preserved across LTO via generated `EXTERN(...)` directives in `lfrfid_externs.ld`.

### API Table Preservation & Resolver

- `targets/f7/api_symbols.csv` and `targets/f18/api_symbols.csv` remain **unchanged** (`API version 88.1`, all `+` LF RFID symbols intact).
- `scripts/fbt_tools/fbt_sdk.py` emits `API_SLOT_SYMBOL(sym, slot_id)` sentinels (`MODULE_SLOT_MARKER(slot_id)`) in `firmware_api_table.h` for symbols backed by `SLOT_MODULES = {"lfrfid": 1}`.
- `applications/services/loader/firmware_api/firmware_api.cpp` intercepts marker hits (`MODULE_SLOT_IS_MARKER`) and delegates to `module_slot_resolve()`.

### Power-Loss-Safe Slot Programming & Loader UX

`lib/flipper_application/module_slots/module_slot.c`:

1. **Fast path (`0 ms`)**: If the in-flash `ModuleSlotHeader` matches `magic`, `abi_version`, `slot_id`, `fw_build_id`, `image_size`, and `payload_crc32`, symbol resolution executes immediately via binary search without touching SD or flash.
2. **Cold / mismatched swap**:
   - Acquires a mutex (`module_slot_mutex`).
   - Shows `"Loading 125 kHz RFID library..."` on a dedicated high-priority `GuiLayerFullscreen` viewport when GUI is active.
   - Reads `/ext/apps_data/slots/lfrfid.slot`, validating header, `fw_build_id`, and `payload_crc32` in RAM *before* erasing any internal flash page.
   - Erases only the flash pages required by `image_size`.
   - Programs with regular double-word writes (`furi_hal_flash_write_dword`, one CPU2 flash-semaphore handshake per double word, all-`0xFF` double words skipped). It must not use `furi_hal_flash_program_page`: that uses fast (row) programming, which ST only supports from code running in SRAM with interrupts masked. The loader runs from internal flash with BLE active, and on real hardware fast programming crashed with a BusFault during the cold load (QEMU does not model this).
   - Programs payload pages `1..N-1` **first**, then header page `0` excluding the first 8-byte doubleword, and finally commits word `0..7` (`magic` + `abi_version` + `slot_id` + `image_size`) **last**. Power loss at any prior step leaves an invalid header, causing a clean re-flash on next access.
   - Calls `furi_hal_flash_flush_cache()` (`__DSB(); __ISB();`) and re-verifies `payload_crc32` in flash before releasing the slot.

## 2. Bundled-App Multi-Library Audit

`scripts/audit_slot_imports.py` scans all application manifests and sources across `applications/main`, `applications/system`, and `applications/external` against `targets/f7/api_symbols.csv` symbol groups (`nfc`, `subghz`, `lfrfid`) and library headers:

- **Scanned**: **259** app directories
- **Mapped API symbols**: `nfc` (488), `subghz` (205), `lfrfid` (36)
- **Single-or-more library usage**:
  - `subghz`: **29** apps
  - `nfc`: **27** apps
  - `lfrfid`: **9** apps
- **Apps importing ≥ 2 slot candidate libraries**: **6** (all in `applications/external/`):

| App | Libraries Imported | Evidence |
|---|---|---|
| `applications/external/quac` | `lfrfid`, `nfc`, `subghz` | `lfrfid_raw_file.h`, `nfc.h`, `cc1101_int_interconnect.h`, ... |
| `applications/external/esubghz_chat` | `nfc`, `subghz` | `crypto1_bit`/`crypto1_byte`, `devices.h`, ... |
| `applications/external/ulc_relay` | `nfc`, `subghz` | `iso14443_3a.h`, `subghz_tx_rx_worker.h` |
| `applications/external/flipper_wedge` | `lfrfid`, `nfc` | `lfrfid_worker.h`, `nfc.h`, ... |
| `applications/external/picopass` | `lfrfid`, `nfc` | `lfrfid_dict_file.h`, `iso13239_crc.h`, ... |
| `applications/external/seader` | `lfrfid`, `nfc` | `lfrfid_dict_file.h`, `lib/nfc/nfc.h`, ... |

**Implication**: In Phases 1–2 (`lfrfid` only in slot, `nfc` and `subghz` resident), all 6 multi-library external apps work with zero conflict. In Phase 3+, if `nfc` and `lfrfid` or `subghz` are placed in slots, they cannot share a single mutually-exclusive slot if `quac`, `flipper_wedge`, `picopass`, `seader`, `esubghz_chat`, or `ulc_relay` need both libraries loaded concurrently without decoupling.

## 3. Measured Metrics (`f7` Release Compact Build)

| Metric | Measured Value |
|---|---|
| `firmware.elf` image size | `783,012 B` (`.text` `611,604 B`, `.rodata` `170,252 B`, `.data` `816 B`, `.bss` `5,016 B`) |
| `firmware.dfu` size | `783,321 B` |
| Free heap (`__heap_end__ - __heap_start__`) | `189,744 B` |
| Module slot reservation (`0x080CE000..0x080D7000`) | `36,864 B` (`36.00 KiB`, `9 × 4 KiB` pages) |
| Free flash below module slot (`__free_flash_start__..0x080CE000`) | `60,764 B` (`59.34 KiB`, `14` free `4 KiB` pages) |
| Total flash free below CPU2 radio stack (`0x080D7000`) | `97,628 B` (`60,764 B` free + `36,864 B` reserved slot) |
| `lfrfid.slot` total size | **`35,288 B`** (`34.46 KiB`, **`95.7%`** of `36,864 B`) |
| `lfrfid.slot` section breakdown | `.slot_header` `312 B` (`24 B` header + `36 × 8 B` entries), `.text`+`.rodata` `34,976 B` |
| `lfrfid.slot` RAM usage (`.data` + `.bss`) | **`0 B`** (`0 B` `.data`, `0 B` `.bss`) |
| Cold slot load time (FlipperEmu QEMU) | **`50 ms`** (`[I][ModuleSlot] Loaded 125 kHz RFID slot (35288 B, 36 syms) in 50ms`; `48 ms` observed in initial smoke boot) |
| Warm hit / post-reboot hit (FlipperEmu QEMU) | **`0 ms`** (validated in flash; zero flash writes across subsequent CLI/app opens and warm reboot) |

## 4. Verification Summary

- `./fbt test_host`: **All 10 host test suites passed** (including `tests/host/module_slots/run.sh` with Python audit tests and C ABI tests under `-fsanitize=address,undefined`, and `tests/host/size_report/run.sh` with 27 tests).
- `./fbt -j4 COMPACT=1 DEBUG=0 SKIP_EXTERNAL=1 copro_dist updater_package`: **Passed** (`lfrfid.slot` bundled into `dist/` and `/ext/apps_data/slots/lfrfid.slot`).
- `./fbt -j4 COMPACT=1 DEBUG=0 SKIP_EXTERNAL=1 FIRMWARE_APP_SET=unit_tests firmware_all`: **Passed**.
- FlipperEmu `rfid_check.py` + slot loader verification: **Passed** (`EM4100`, `H10301`, `Indala26`, `Nexwatch`, `AWID`, `Pyramid` `emulate`/`read`/`write`; `Radio Key` `emulate` via `125 kHz RFID` GUI app + `read`; explicit `loader open "125 kHz RFID"`, `/int` integrity, and warm-reboot `0 ms` cache hit).
- FlipperEmu `smoke`: **28/28 checks passed** (`64 s`, zero crashes).
- FlipperEmu `update`: **36/36 checks passed** (`144 s`, OTA + `run --update`, CPU2 FUS stack operations, zero crashes).
- `targets/f7/api_symbols.csv` & `targets/f18/api_symbols.csv`: **0 diff** (API `88.1` preserved).

## 5. Go / No-Go Recommendation

**Recommendation: GO** for landing Phases 1–2 as the validated module-slot foundation, with targeted hardware sign-off before expanding to Phase 3 multi-library swapping:

1. **Why GO**:
   - The fixed-address XIP slot architecture works end-to-end with **0 B RAM overhead**, **no firmware ABI break** (`api_symbols.csv` untouched), **power-loss-safe atomic header commit**, and transparent resolution across both GUI apps (`lfrfid.fap`) and CLI plugins (`cli_rfid.fal`).
   - Host ASan/UBSan tests and full FlipperEmu regression (`rfid`, `smoke`, `update`) are completely green.
2. **Important Findings & Caveats for Phase 3**:
   - **Single-slot net flash break-even**: Removing `liblfrfid` from resident flash freed ~`35 KiB`, while reserving `36 KiB` (`9` pages) for `lfrfid`'s exclusive slot plus ~`1 KiB` of resident slot infrastructure leaves `60,764 B` free below `0x080CE000`. Meaningful net flash savings (80–150+ KiB) require **Phase 3+** where multiple large libraries (`subghz`, `nfc`, `lfrfid`) multiplex over shared slot pages (`max(slot_sizes)` instead of `sum(resident_sizes)`).
   - **Headroom inside 36 KiB**: `lfrfid.slot` uses `35,288 / 36,864 B` (`95.7%`), leaving `1,576 B` headroom; adding new LF RFID protocols later will require expanding the slot to 10 pages (`40 KiB`) unless shared code is trimmed.
   - **Hardware verification pending**: Real STM32WB55 flash erase/program latency (expected ~250–350 ms on real silicon vs `50 ms` in QEMU) and CPU2 BLE coexistence during flash writes (`furi_hal_flash_erase` / `write_dword`) require verification on physical hardware.
