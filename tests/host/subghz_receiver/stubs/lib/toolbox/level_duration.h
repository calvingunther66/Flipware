#pragma once

#include <stdint.h>

typedef union {
    struct {
        uint32_t level : 1;
        uint32_t duration : 31;
    };
    uint32_t raw;
} LevelDuration;
