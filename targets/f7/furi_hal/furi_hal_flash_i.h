#pragma once

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FURI_HAL_FLASH_MODULE_SLOT_START (0x080CE000U)
#define FURI_HAL_FLASH_MODULE_SLOT_PAGES (9U)
#define FURI_HAL_FLASH_MODULE_SLOT_SIZE  (FURI_HAL_FLASH_MODULE_SLOT_PAGES * 4096U)
#define FURI_HAL_FLASH_MODULE_SLOT_END \
    (FURI_HAL_FLASH_MODULE_SLOT_START + FURI_HAL_FLASH_MODULE_SLOT_SIZE)

/** Flush instruction and data caches after flash programming */
void furi_hal_flash_flush_cache(void);

/** Get fixed start address of the XIP module slot in internal flash */
size_t furi_hal_flash_get_module_slot_start(void);

/** Get reserved byte size of the XIP module slot */
size_t furi_hal_flash_get_module_slot_size(void);

#ifdef __cplusplus
}
#endif
