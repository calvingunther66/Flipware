# RAM Headroom (Stage 2.5, Issue #49)

Measured in FlipperEmu (`f7`, target `C`, total heap `189,720 B`), comparing pre-optimization `dev` (`62592c8dd`) against `agy/stage2-2.5-ram-headroom` rebased onto `dev` (`dbf583963`, including #176 SD-plugin protocol split).

## Summary of Changes

1. **Desktop animation freeze sizing fix (`applications/services/desktop/animations/views/bubble_animation_view.c`)**
   - `bubble_animation_clone_first_frame()` previously omitted `/ 8` when computing uncompressed 1-bpp XBM size (`ROUND_UP_TO(width, 8) * height + 1`), allocating up to `8,193 B` per cloned frame (and reading past the source buffer).
   - Fixed it to allocate the exact compressed payload size (`4 + compressed_buff_size`) or packed 1-bpp XBM size (`ROUND_UP_TO(width, 8) / 8 * height + 1`). This saves ~330–400 B on compact built-in animations and up to ~7.5 KiB when large custom asset-pack animations (such as 128x64 frames) are frozen during app launches.

2. **Sub-GHz lazy view allocation (`applications/main/subghz/subghz.c`, `subghz_i.h`, `scenes/*.c`)**
   - Deferred allocation of `Popup`, `TextInput`, `ByteInput`, `Widget`, `VariableItemList`, `SubGhzViewReceiver`, `SubGhzViewTransmitter`, `SubGhzFrequencyAnalyzer`, and `SubGhzReadRAW` via `subghz_get_*()` helpers and unified cleanup via `subghz_release_lazy_view()`.
   - Non-Read views are allocated only when their scenes are entered and released on exit (or in `subghz_free()` if closed via loader/RPC). Guarded with `#ifndef SUBGHZ_ADD_MANUALLY`.

3. **Sub-GHz worker, plugin reserve, keystore, and history headroom**
   - `applications/main/subghz/helpers/subghz_txrx.c`: initialized `subghz_devices_init()` and external CC1101 probe *before* `subghz_plugins_select()` so external radio plugin RAM (~8 KiB) is reflected in heap checks before protocol bundles load.
   - `applications/main/subghz/helpers/subghz_plugins.c`: raised `SUBGHZ_PLUGINS_HEAP_RESERVE` from `12 * 1024` to `28 * 1024` and checked `memmgr_heap_get_max_free_block()` before loading bundles, keeping `>= 10 KiB` capture headroom when RPC is active while still loading all 5 AM bundles (`ws1`, `ws2`, `ws3`, `tpms`, `x10`) in standalone non-RPC sessions.
   - `lib/subghz/subghz_worker.c`: reduced `SUBGHZ_WORKER_STREAM_SAMPLES` from `2048` (`8,192 B`) to `512` (`2,048 B`), freeing `6,144 B` during Sub-GHz Read and Read RAW.
   - `lib/subghz/subghz_keystore_i.h`: raised `SUBGHZ_KEYSTORE_LAZY_MIN_FREE_HEAP` from `12 * 1024` to `22 * 1024` so KeeLoq signals do not trigger the ~9 KiB manufacturer table load when doing so would starve capture history and RPC.
   - `applications/main/subghz/subghz_history.c` & `subghz_last_settings.c`: raised `SUBGHZ_HISTORY_FREE_HEAP` from `4 * 1024` to `8 * 1024` (matching `delete_old_headroom`) and zero-initialized `SubGhzLastSettings` via `calloc()`.

4. **Loader & ELF low-memory launch guards (`applications/services/loader/`, `lib/flipper_application/elf/elf_file.c`)**
   - Extracted `loader_mem_fits()` in `applications/services/loader/loader_mem.h` to check both `max_free_block` (`stack_size + 512 + extra_margin`) and total `free_heap` (`stack_size + 2048 + extra_margin`).
   - Added a pre-map headroom check (`LOADER_APP_MAP_MARGIN = 1024 B`) before `flipper_application_map_to_memory()` with asset-pack unload retry and state reset (`unloaded_asset_packs = false`) on failure.
   - Guarded unchecked `malloc()` paths in `elf_file.c` (`elf_create_trampoline`, `elf_load_debug_link`, `elf_relocate_fast`, `elf_find_section_fast`, `elf_file_init_debug_info`) via `elf_try_malloc()`.
   - Added ASan/UBSan host test `tests/host/loader_mem/`.

## FlipperEmu RAM Measurements (`free` CLI, total heap 189,720 B)

| Scenario | Baseline Free (B) | Baseline Max Block (B) | After Free (B) | After Max Block (B) | Delta Free (B) |
|---|---:|---:|---:|---:|---:|
| Idle (BT off) | 141,288 | 140,832 | 141,288 | 140,832 | +0 |
| Idle (BT on) | 140,520 | 96,128 | 140,496 | 133,408 | -24 |
| Idle + BLE RPC stream | 128,528 | 96,128 | 128,480 | 128,248 | -48 |
| Sub-GHz menu | 16,584 | 13,336 | 22,424 | 19,176 | +5,840 |
| Sub-GHz Read (no RPC) | 6,312 | 5,600 | 17,800 | 17,584 | +11,488 |
| **Sub-GHz Read + BLE RPC stream** | **OOM / failed (0 frames)** | **n/a** | **14,104 (13.77 KiB)** | **13,960** | **Pass (`>= 10 KiB`)** |
| Sub-GHz Read + RPC after 56 RX (incl. KeeLoq) | n/a | n/a | 2,504 | 2,360 | 0 crashes / 0 reboots |
| NFC menu | 90,800 | 87,464 | 91,160 | 87,824 | +360 |
| NFC Read | 83,416 | 83,072 | 84,360 | 83,952 | +944 |
| Bad KB | 109,792 | 96,128 | 110,088 | 106,480 | +296 |
| External SD `.fap` (`gpio.fap`) | 123,304 | 96,128 | 123,664 | 120,256 | +360 |

## Firmware Flash & RAM Delta (`scripts/size_report.py`, `f7`)

- **Pre-#176 delta (`62592c8dd` baseline):** `814,036 B` -> `814,444 B` (**`+408 B`**, within the `512 B` budget without `flash-budget`)
- **Rebased image (`dbf583963` + #49):** `766,732 B` (`113,908 B` / `111.24 KiB` free flash below radio stack, 27 free 4 KiB pages)
- **`.data` / `.bss`:** `864 B` (`+0 B`) / `4,992 B` (`+0 B`)

## Later: decoders by band, receive-only bundles, short calls

After the protocols moved to SD card bundles, Read had room for few of them, so most everyday
remotes were not decoded. Bundles are now loaded in the order of the band in use, without their
encoders, and the app is built with `-mno-long-calls` (see `documentation/SubGhzPlugins.md`).
Measured with `scripts/ram_headroom_check.py`, total heap `189,304 B`:

| Scenario | Free (B) | Max Block (B) |
|---|---:|---:|
| Idle (BT off) | 140,496 | 139,976 |
| Sub-GHz menu | 55,104 | 49,472 |
| Sub-GHz Read (no RPC) | 15,432 | 15,376 |
| Sub-GHz Read + BLE RPC stream | 15,248 | 15,248 |
| Sub-GHz Read + RPC after 56 RX (incl. KeeLoq) | 3,320 | 3,024 |
| NFC menu | 79,480 | 76,080 |
| NFC Read | 71,136 | 68,008 |
| Bad KB | 108,752 | 105,088 |
| External SD `.fap` (`gpio.fap`) | 122,776 | 119,272 |

The Sub-GHz menu gained the most because bundles are not loaded until receiving starts. The free
heap in Read is what the loader leaves on purpose: it adds bundles until the reserve is reached.

## Later: every decoder in the module slot

With the decoders in flash (`documentation/ModuleSlots.md`) Read has all of them at once and more
memory than before. The receive-only bundles and the order by band are gone. Same script, total
heap `189,200 B`:

| Scenario | Free (B) | Max Block (B) |
|---|---:|---:|
| Idle (BT off) | 140,112 | 139,648 |
| Sub-GHz menu | 54,888 | 49,448 |
| Sub-GHz Read (no RPC) | 31,024 | 31,024 |
| Sub-GHz Read + BLE RPC stream | 19,584 | 19,584 |
| Sub-GHz Read + RPC after 56 RX (incl. KeeLoq) | 3,336 | 3,296 |
| NFC menu | 79,112 | 75,712 |
| NFC Read | 70,768 | 67,640 |
| Bad KB | 108,352 | 104,688 |
| External SD `.fap` (`gpio.fap`) | 117,336 | 113,832 |

The numbers include what the `free` command itself uses while it runs. With the history full and the
screen stream on, received signals still open and close.

## Reproducing

CI runs the first command on every pull request (the `ram` emulator check).

```bash
python3 scripts/ram_headroom_check.py dist/f7-C/flipper-z-f7-update-*.tgz --timeout 180
tests/host/loader_mem/run.sh
```
