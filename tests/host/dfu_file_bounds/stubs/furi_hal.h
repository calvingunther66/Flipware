#pragma once

#include <stddef.h>
#include <stdint.h>

size_t furi_hal_flash_get_page_size(void);
size_t furi_hal_flash_get_base(void);
const void* furi_hal_flash_get_free_end_address(void);
int16_t furi_hal_flash_get_page_number(size_t address);
