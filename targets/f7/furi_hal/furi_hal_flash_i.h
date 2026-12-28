#pragma once

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Module slots: flash that the loader programs with a library from the SD card.
 * See documentation/ModuleSlots.md. Keep the addresses in step with SLOT_LAYOUT in
 * firmware.scons and with stm32wb55xx_flash.ld (tests/host/module_slots checks that). */

/** NFC or Sub-GHz */
#define FURI_HAL_FLASH_MODULE_SLOT_MAIN_START  (0x080AC000U)
#define FURI_HAL_FLASH_MODULE_SLOT_MAIN_SIZE   (0x20000U)
/** 125 kHz RFID */
#define FURI_HAL_FLASH_MODULE_SLOT_SMALL_START (0x080CC000U)
#define FURI_HAL_FLASH_MODULE_SLOT_SMALL_SIZE  (0xA000U)
/** One page that counts how often the slots were programmed. Its address must not change
 *  between firmware versions, or the count starts again. */
#define FURI_HAL_FLASH_MODULE_SLOT_JOURNAL     (0x080D6000U)

/** Flush instruction and data caches after flash programming */
void furi_hal_flash_flush_cache(void);

/** Get address of the page that counts slot programming cycles */
size_t furi_hal_flash_get_module_slot_journal(void);

/** Check that the slots and the journal are below the radio stack, which owns the end of the
 *  flash. Its size depends on the stack that is installed. */
bool furi_hal_flash_module_slots_are_writable(void);

/** Read a range of flash that may have lost power while it was erased or programmed.
 *
 * Such a double word can have an uncorrectable ECC error, and reading it raises an NMI.
 * This function reads the range with the NMI expected.
 *
 * @return     true if the whole range can be read
 */
bool furi_hal_flash_probe(size_t address, size_t size);

/** Handle an NMI that came from a flash ECC error. Crashes unless furi_hal_flash_probe() is
 *  running.
 *
 * @return     true if the NMI was a flash ECC error
 */
bool furi_hal_flash_nmi_handler(void);

#ifdef __cplusplus
}
#endif
