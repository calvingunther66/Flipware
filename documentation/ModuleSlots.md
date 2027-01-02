# Flash module slots

Some libraries are too big to keep in the firmware all the time. They are on the SD card
as `.slot` files, and the firmware programs one into a reserved part of the internal
flash when an app first needs it. The code then runs from flash: it takes no RAM, and it
stays there, so the next start of the app is as quick as before. Roadmap issue:
[#106](https://github.com/calvingunther66/flipware/issues/106).

| Slot | Address | Size | Library |
|---|---|---:|---|
| Main | `0x080A7000` | 148 KiB | NFC (`nfc.slot`) or Sub-GHz (`subghz.slot`) |
| Small | `0x080CC000` | 40 KiB | 125 kHz RFID (`lfrfid.slot`) |
| Wear journal | `0x080D6000` | 4 KiB | how often the slots were programmed |

The radio stack starts right after it, at `0x080D7000`. RFID has a slot of its own because
Picopass, Seader, Flipper Wedge and Quac! use it together with NFC.

## What you see

NFC and Sub-GHz take turns in the main slot. When you open one after you used the other,
the screen shows "Loading NFC library..." or "Loading Sub-GHz library..." for a moment.
While you stay with one of them nothing is loaded, also after a reboot. 125 kHz RFID is
loaded once after a firmware update. If a library can't be loaded, the app doesn't open and a message says why. The rest of
the firmware keeps working.

| Message | Meaning | What to do |
|---|---|---|
| Library Not Found | The `.slot` file isn't on the SD card, or there is no card | Put the card back, or install the firmware again |
| Library Damaged | The file is damaged, or it belongs to another firmware build | Install the firmware again |
| Library In Use | An app that is open uses the other library of this slot | Close that app first |
| Flash Error | The flash didn't hold what was written | Try again. If it keeps coming back, see the next one |
| Flash Wear Limit | The slot was programmed 10,000 times, which is what the chip is rated for | See below |

**At the wear limit** the library that is in the slot keeps working, but no other one is
loaded. Many chips last much longer than their rating. To go on at your own risk, put an
empty file called `ignore_wear` in `apps_data/slots` on the SD card.

## What happens to a library on its way into flash

`lib/flipper_application/module_slots/module_slot.c` does this when an app imports a
function from a library that isn't resident:

1. **Look in the slot.** An image with the right header, firmware build and CRC is used as
   it is. The CRC over the whole image is checked on the first use after every boot, before
   any code from it runs. If the file on the card has another CRC, the file wins. If there
   is no file, the copy in flash is enough.
2. **Check the file** completely, before anything is erased.
3. **Refuse** if another app uses the slot, or at the wear limit.
4. **Count** the load in the wear journal.
5. **Erase and program.** The first page is erased first, and the first 8 bytes of the
   header, without which the slot counts as empty, are written last. A power loss at any
   point therefore leaves an empty slot, and the next use loads the library again.
6. **Read it back** and compare the CRC.

An app holds its slots from its first import until it is closed, so a library can't be
replaced while its code runs. With an NFC app open, the `subghz` command on the USB CLI
answers "Library In Use", and the other way around.

Two rules for the flash code that an emulator doesn't show:

- Program with `furi_hal_flash_write_dword()`, never `furi_hal_flash_program_page()`. The
  page function uses the fast mode, which only works from code in RAM with interrupts off.
  Here it ended in a bus fault on a real device (#405).
- A double word that lost power while it was written can raise an NMI when it is read.
  Read flash that was not verified since boot through `furi_hal_flash_probe()` first.

## The image

`ModuleSlotHeader` (48 bytes, `module_slot_i.h`), a table of exported functions sorted by
hash, then the library's code and constants, linked to run at the address of its slot
(`targets/f7/module_slot.ld`). Its `.data` and `.bss` go into 64 bytes of RAM that the
firmware keeps for each slot; the linker stops the build if they don't fit.

An image fits exactly one firmware build: it calls the firmware at fixed addresses. The
build ID in the header is the CRC of the firmware's API table.

The public API doesn't change. `targets/f7/api_symbols.csv` still lists every function,
and apps are built and started as before. For a function in a slot, the firmware's symbol
table has the number of the library instead of an address, and `module_slot_resolve()`
gives the real one.

## For developers

**Resident code can't call a library in a slot.** The linker reports it as an undefined
reference. Move the caller into a plugin (`.fal`) or an app.

**Apps that use two libraries of the same slot** can't work, and the build stops with a
message that says so. Give such an app its own copy of the smaller library with
`SLOT_EMBED_LIBS` in `firmware.scons`. ESubGHz Chat, Quac! and ULC Relay have one of
Sub-GHz. It costs RAM while the app runs. `scripts/audit_slot_imports.py` lists the bundled
apps that use more than one library.

**More source files for a library in a slot:** `SLOT_EXTRA_SOURCES` in `firmware.scons`.
Sub-GHz uses it for its protocol plugins: the image has all of them, so the app doesn't
have to load any into RAM. Their list is
`applications/main/subghz/plugins/slot_registry.c`, and a test checks that it matches the
bundles. Apps with their own copy of the library (`SLOT_EMBED_LIBS`) don't get these, they
can still load the bundles from the SD card.

**To move a library into a slot:** add it to `SLOT_MODULES` and `SLOT_LAYOUT` in
`firmware.scons` and to `module_slot_libraries` in `module_slot.c`, and take it out of
`targets/f7/target.json`.

**To move or resize a slot:** change `furi_hal_flash_i.h`, `stm32wb55xx_flash.ld` and
`SLOT_LAYOUT`. A test checks that the three agree. Leave the journal page where it is, or
the count starts again.

**Unit tests** that need an internal function of a library in a slot: add it to
`SLOT_TEST_SYMBOLS` in `firmware.scons` and to `unit_test_api_table_i.h`.

## Checks

| Check | What it covers |
|---|---|
| `tests/host/module_slots/run.sh` | The real `module_slot.c` on a model of the flash: power cut at every single erase and write, damaged files and flash, worn pages, the journal, a slot in use, and the memory layout |
| `emulator / emulator (slots)` | The real firmware in FlipperEmu: normal use, a flipped bit in flash, a missing and a damaged file, power loss in the middle of a load, the wear limit |
| Size report of the Build job | How full each slot is, and what is left for the firmware |

The emulator doesn't model how long real flash takes, the radio stack's part in flash
writes, or the errors of a double word that was cut short. Those need a real device.
