#pragma once
#include <stddef.h>
#include <stdint.h>

uint32_t furi_hal_random_get(void);
void furi_hal_random_fill_buf(uint8_t* buf, uint32_t len);
