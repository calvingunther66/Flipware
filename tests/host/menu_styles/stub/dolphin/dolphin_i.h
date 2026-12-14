#pragma once
#include <stdint.h>

#define RECORD_DOLPHIN "dolphin"

typedef struct {
    struct {
        uint32_t icounter;
    } data;
} DolphinState;

typedef struct {
    DolphinState* state;
} Dolphin;
