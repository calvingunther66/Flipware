#pragma once
#include <stdint.h>

static inline uint8_t dolphin_get_level(uint32_t icounter) {
    (void)icounter;
    return 1;
}
