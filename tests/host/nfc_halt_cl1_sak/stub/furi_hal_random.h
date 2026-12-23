#pragma once

#include <stddef.h>
#include <stdint.h>

static inline void furi_hal_random_fill_buf(uint8_t* buf, uint32_t len) {
    for(uint32_t i = 0; i < len; i++) {
        buf[i] = (uint8_t)(0x11U + i);
    }
}
