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
static inline uint8_t dolphin_get_level(uint32_t icounter) {
    (void)icounter;
    return 1;
}
