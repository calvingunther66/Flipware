#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <core/kernel.h>
#include <core/stream_buffer.h>

typedef struct {
    uint32_t CYCCNT;
} MockDwtRegs;

extern MockDwtRegs* DWT;

uint32_t furi_hal_cortex_instructions_per_microsecond(void);
