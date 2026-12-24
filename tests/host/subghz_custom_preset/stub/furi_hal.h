#pragma once

#include <stdbool.h>
#include <stdint.h>

static inline bool furi_hal_subghz_is_frequency_valid(uint32_t value) {
    return (value >= 300000000U && value <= 348000000U) ||
           (value >= 387000000U && value <= 464000000U) ||
           (value >= 779000000U && value <= 928000000U);
}
