#pragma once

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FURI_HAL_FLASH_MODULE_SLOT_START (0x080B6000U)
#define FURI_HAL_FLASH_MODULE_SLOT_PAGES (32U)
#define FURI_HAL_FLASH_MODULE_SLOT_SIZE  (FURI_HAL_FLASH_MODULE_SLOT_PAGES * 4096U)
#define FURI_HAL_FLASH_MODULE_SLOT_END \
    (FURI_HAL_FLASH_MODULE_SLOT_START + FURI_HAL_FLASH_MODULE_SLOT_SIZE)

/** One page above the slot counts how often the slot was programmed. Its address must not
 *  change between firmware versions, or the count starts again. */
#define FURI_HAL_FLASH_MODULE_SLOT_JOURNAL (FURI_HAL_FLASH_MODULE_SLOT_END)

/** Flush instruction and data caches after flash programming */
void furi_hal_flash_flush_cache(void);

/** Get fixed start address of the XIP module slot in internal flash */
size_t furi_hal_flash_get_module_slot_start(void);

/** Get reserved byte size of the XIP module slot */
size_t furi_hal_flash_get_module_slot_size(void);

/** Get address of the page that counts slot programming cycles */
size_t furi_hal_flash_get_module_slot_journal(void);

/** Check that the slot and its journal are below the radio stack, which owns the end of the
 *  flash. Its size depends on the stack that is installed. */
bool furi_hal_flash_module_slot_is_writable(void);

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
