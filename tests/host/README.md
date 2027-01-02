# Host tests

Tests that build firmware code with the PC compiler, so they run in seconds and
in CI without a toolchain or a device. Each directory has a `run.sh` that builds
and runs one test; a non-zero exit means it failed.

| Test | What it covers |
| --- | --- |
| `host_auth` | Host sign-in core: known-answer vectors, parser and DER fuzzing, ASan and UBSan |
| `hostauth_fido2` | `scripts/hostauth-fido2/flipware_auth_fido2.py`: grant validation, IPC timeouts, Linux udev remediation, headless prompts, service lifecycle, guided setup, and event-driven serial reads |
| `expansion_worker` | The real `expansion_worker.c` against a scripted module: windows and stop-and-wait, refused, cancelled and cut-off jobs, RPC and coproc taking turns, results and events with bad order, size, or no memory (ASan and UBSan) |
| `lfrfid_manual_format` | 125 kHz RFID "Add Manually" formats and the protocols behind them |
| `subghz_plugins` | The Sub-GHz plugin bundle table matches the plugin sources and the app manifest |
| `subghz_receiver` | Cached `active_slots` decoder dispatch array in `lib/subghz/receiver.c`: dispatch order, `filter`/`ignore_filter` toggles, empty registry and `NULL` feed edge cases, zero-allocation filter updates, unchanged reset/callback/name lookup, and 86-slot benchmark (ASan and UBSan) |
| `menu_styles` | The `MenuStyle` enum matches `menu.c`'s plugin table, plugin sources, and `gui/application.fam` |
| `subghz_compare` | Sub-GHz capture compare (the test source sits in `applications/main/subghz/helpers/tests/`) |
| `subghz_custom_preset` | Custom preset validation before appending in `lib/subghz/subghz_setting.c`: delete-then-malformed double-free regression, missing/empty/odd/invalid-hex/oversized rejection, 512-byte boundary, and `setting_user` recovery (ASan and UBSan) |
| `infrared_decoder` | Every infrared protocol round-trips, and random and damaged timings never break a decoder (ASan and UBSan) |
| `text_input` | On-screen keyboard drawing with texts up to 600 characters and every cursor position (ASan and UBSan) |
| `number_input` | Characters typed over RPC into the number keyboard: digits, limits, sign, Backspace, Enter, and letters left alone (ASan and UBSan) |
| `u2f_view` | U2F/FIDO2 prompt and Device UV PIN hardware-only input enforcement (ASan and UBSan) |
| `zerofido_security` | ZeroFIDO hardware-only input enforcement on approval, assertion-selection, and PIN-confirm views plus `FuriHalRtcFlagLock` gating across CTAP2, ClientPIN, and U2F (ASan and UBSan) |
| `elements_fit_width` | Single-pass u8g2 UTF-8 prefix fitting in `canvas.c` / `elements.c`: equivalence across all built-in fonts, UTF-8 boundaries, narrow widths, O(K) lookup regression, and microbenchmark (ASan and UBSan) |
| `release_notes` | Release notes are read from the tag's `CHANGELOG.md` section only |
| `vgm_bench` | VGM Bench: how captures are kept, drawn, measured and saved as VCD, and the UART, I2C, SPI and 1-Wire decoders on signals from the VGM firmware's own generator and on noise (ASan and UBSan) |
| `vgm_display` | `scripts/vgm_display.py`: stream decoder with split, damaged and unknown messages, message encoding within the firmware's 64-byte buffer, keyboard mapping, port detection, and `--send`/`--screenshot` against a modelled VGM |
| `size_report` | `scripts/size_report.py`: ELF section and symbol sizes, radio address, comparison with the last build, and the free-flash and growth gates |
| `canvas_bitmap` | Direct ST756x unrotated bitmap fast path in `canvas.c`: 1,024-byte framebuffer parity, fallback paths, and zero `u8g2_DrawHVLine` call regression check (ASan and UBSan) |
| `rpc_storage_staging` | 4,096-byte multi-sector staging buffer in `rpc_storage.c`: boundary sizes, 8x Storage IPC & SD `CMD18`/`CMD25` reduction, low-heap fallback, interrupted writes, and error propagation (ASan and UBSan) |
| `rpc_null_strings` | NULL `FT_POINTER` protobuf string validation in `rpc_property.c`, `rpc_system.c`, and `update_operation.c` under ASan and UBSan |
| `rpc_gui_virtual_display` | Virtual display `first_frame` and `ScreenFrame` data pointer and byte-length validation in `rpc_gui.c` (ASan and UBSan) |
| `rpc_gpio` | Protobuf enum validation in `rpc_gpio.c`: valid pins, modes, and pull modes plus out-of-range enum rejection with `ERROR_INVALID_PARAMETERS` and zero HAL calls (ASan and UBSan) |
| `storage_copy_md5` | Adaptive 4,096-byte transfer buffers with 512-byte low-RAM fallback in `stream_copy`, `storage_file_copy_to_file`, and `md5_calc_file`: 64 KiB 8x IPC reduction benchmark, low-heap threshold, small-transfer 512B allocation, cursor preservation, and error propagation (ASan and UBSan) |
| `archive_favorites` | Buffered stream I/O and single-stat read path in `archive_favorites.c`: count, read, rescan, delete, rename, save, failure safety, and Storage IPC reduction (ASan and UBSan) |
| `archive_search` | Display redraw throttling (250 ms after `MENU_ITEMS`), consolidated final commit, zero-match, `DirWalkError`, open failure, cancellation, and 32-bit tick wraparound in `archive_scene_search.c` (ASan and UBSan) |
| `elf_section_batch` | Batched ELF section-table reads, `.shstrtab` caching, and cached `.fapmeta`/`.fapassets` spans in `elf_file.c`: 20-section IPC budget (92 -> 8), large `.shstrtab` and low-heap fallbacks, missing `.fapassets` zero-IPC lookup, `preload_manifest` + `preload`, and truncated file cleanup (ASan and UBSan) |
| `text_scroll` | Read-only cursor wrapping in `widget_element_text_scroll.c`: baseline parity across control codes, wraps, unknown escapes, and trailing `\e`, zero `furi_string_right`/`memmove` regression check, and 4 KB benchmark (ASan and UBSan) |
| `view_dispatcher` | `view_dispatcher_check_id` registration, lookup, removal, and re-registration lifecycle in `view_dispatcher.c` (ASan and UBSan) |
| `abi_superset` | `targets/f7/api_symbols.csv` and `targets/f18/api_symbols.csv` Official 88.2 symbol exports and `scripts/check_abi_superset.py` validator |
| `tar_archive_extract` | Negative `mtar_read_data` error rejection, short `storage_file_write` failure, zero-byte and multi-block extraction, compressed stream errors, and >`UINT16_MAX` read/write non-truncation in `tar_archive.c` (ASan and UBSan) |
| `compress_icon` | Direct in-memory heatshrink icon decompression in `lib/toolbox/compress.c`: byte-identical parity, exact-fit/overflow/truncation checks, zero `malloc`/`calloc`/`free` calls via linker wrapping, and before/after throughput benchmark (ASan and UBSan) |
| `storage_lazy_open` | Lazy `FuriEventFlag` allocation and `FuriPubSub` subscription on `FSE_ALREADY_OPEN` contention in `storage_file_open` and `storage_dir_open`: zero-allocation uncontended fast path, non-contention error preservation, subscribe-window release without lost wakeup, spurious close retries, and 100k open/close benchmark (ASan and UBSan) |
| `animation_storage` | `animation_storage_load_frames` in `animation_storage.c`: valid/boundary, missing, directory, empty (0-byte), oversized, and short-read frame handling with zero handle/memory leaks and zero per-frame `storage_common_stat` (`f_stat`) calls on `L1_Sad_song_128x64` (63 frames) (ASan and UBSan) |
| `fbt_extapps` | `scripts/fbt_tools/fbt_extapps.py`: SDK and NFC API symbol table caching, thread safety, invalidation, missing-header fallback, dependency/alias configuration, and 220-target parse-speedup benchmark |
| `flipper_assets` | `scripts/flipper/assets/test_tarball.py` and `test_icon.py`: deterministic USTAR/gzip/heatshrink archive packaging, metadata normalization, `__pycache__` filtering, non-byte-aligned 1-bit bitmap conversion, XBM round-trip regression prevention, standalone `asset_packer.py` execution, and Dolphin animation frame ordering |
| `nfc_iso14443_3a_poller` | ISO 14443-3A poller cascade level and UID bounds in `iso14443_3a_poller_activate`: valid 4-, 7-, and 10-byte UIDs plus malformed 3-cascade `0x88` and 5-cascade overflow rejection (ASan and UBSan) |
| `nfc_felica_poller` | FeliCa poller polling, Read Without Encryption, and Write Without Encryption response frame length, response code, and `block_count` validation in `felica_poller_i.c` (ASan and UBSan) |
| `nfc_rx_capacity` | `bit_buffer_copy_bytes_with_parity` capacity enforcement and zero-bit guard plus `nfc_iso14443a_poller_trx_custom_parity`, `nfc_poller_trx`, `nfc_iso14443a_poller_trx_short_frame`, and `nfc_iso14443a_poller_trx_sdd_frame` RX buffer capacity validation (ASan and UBSan) |
| `nfc_type_4_tag_write` | Type 4 Tag listener `UPDATE BINARY` NLEN header clamping, partial NLEN byte preservation, `ndef_max_len` bounds validation, `lc == 0` handling, multi-chunk NDEF writes, and `ndef_write_lock` enforcement in `type_4_tag_listener_i.c` (ASan and UBSan) |
| `emv_tlv` | EMV NFC TLV parser and poller bounds, length, recursion depth, PDOL, AFL, and transaction log checks in `lib/nfc/protocols/emv/emv_poller_i.c` (ASan and UBSan) |
| `nfc_ndef_parser` | Exact NDEF record type length matching, bounded SmartPoster recursion depth, heap type cleanup on rejection, and standard/SmartPoster parsing in `applications/main/nfc/plugins/supported_cards/ndef.c` (ASan and UBSan) |
| `browser_archive_move` | Shallow `INIT_MOVE`/`MOVE`/`SWAP` hooks, `push_move` ownership transfer, and `selected` `FuriString` cleanup in `file_browser.c`, `archive_files.h`, and `archive_browser.c`: sort order parity, custom icon integrity, zero leaks across repeated 220-item directory opens, zero swap/move heap allocations via linker wrapping, and 220-item before/after benchmark (ASan and UBSan) |
| `js_storage_read_directory` | Hoisted volume `storage_common_timestamp` and error-path `storage_file_free` cleanup in `js_storage.c`: `FileInfo[]` payload parity, IPC reduction (`2N + 3` -> `N + 4`), empty/missing directory handling, and timestamp-error handle cleanup (ASan and UBSan) |
| `js_gui_icon_fxbm` | FXBM header bounds, integer underflow/overflow rejection, dimension vs. frame-size validation, `malloc` `NULL` handling, truncated reads, and valid icon loading in `applications/system/js_app/modules/js_gui/icon.c` (ASan and UBSan) |
| `js_console_view` | Hoisted `strlen` and batched 8-line ring-buffer updates in `applications/system/js_app/views/console_view.c`: empty/incomplete-UTF-8 zero-lock skip, single-lock/single-redraw 40-line 1,000-byte print, UTF-8 replacement, `LINE_BREAKS_MAX` `"..."` trimming, baseline parity, and before/after benchmark (ASan and UBSan) |
| `dfu_file_bounds` | Overflow-safe DFU element bounds, remaining-payload validation, zero-length and boundary-end elements, and non-wrapping out-of-range skip preservation in `lib/update_util/dfu_file.c` (ASan and UBSan) |
| `lfrfid_raw_file` | `max_buffer_size` zero and 16 KiB upper-bound validation, zero-allocation rejection, repeated header re-read cleanup, and OOM handling in `lib/lfrfid/lfrfid_raw_file.c` (ASan and UBSan) |
| `storage_alias_cache` | Mount-scoped `/int` and `/data` alias directory gating and caching in `storage_processing.c`: `create_folders == false` skip on read-only commands, per-mount `mount_generation` invalidation on unmount/remount/format/hot-plug, case-insensitive trailing-slash invalidation on remove/rename, failure non-caching, and before/after `f_stat` call count verification (ASan and UBSan) |
| `battery_info` | Battery Info summary detail hint (`OK: details`), quick-access (`alt`) detail toggling via OK/Up/Down while preserving Left/Right navigation, signed sub-zero Celsius/Fahrenheit formatting, and 128x64 u8g2 layout overlap checks in `battery_info.c` (ASan and UBSan) |
| `subghz_bin_raw` | Strict upload bounds checks in `lib/subghz/blocks/encoder.c`, preserved 2560-entry BinRAW encoder upload capacity and `front` reset across reloads, overflow/empty rejection, and 8.5 KB BinRAW decoder capture buffer release/re-allocation in `lib/subghz/protocols/bin_raw.c` (ASan, UBSan, and allocator tracking) |

Run them all with `./fbt test_host` (`ARGS="host_auth"` for one) or
`tests/host/run.sh [name...]`. Needs `gcc`, Python 3 with `cryptography`, `fido2`,
`Pillow`, and `heatshrink2` (point `PYTHON` at that interpreter), and the submodules
`lib/mbedtls`, `lib/mlib`, `lib/microtar`, and `lib/heatshrink`.
CI: `.github/workflows/host-tests.yml`. The check reports as **`host-tests`** (the job
id, not the workflow name). To make it a required check, use exactly that name in the
`dev` ruleset, and change the ruleset together with the job id if the job is ever renamed.
Its Python packages are pinned (`cryptography>=42,<51`, `fido2>=2.2,<3`,
`Pillow>=10,<14`, `heatshrink2>=0.12,<1`) to the versions the tests were run with.

## Adding a test

1. Make `tests/host/<name>/run.sh` (executable). Build with `-Wall -Wextra -Werror` and
   the sanitizers where the code allows, run the binary, and exit non-zero on failure.
2. For firmware code that includes `<furi.h>`, compile against `tests/host/shim`
   (see its README) instead of pulling in the RTOS.
3. `tests/host/run.sh` finds the new directory by itself, so nothing else needs editing.
