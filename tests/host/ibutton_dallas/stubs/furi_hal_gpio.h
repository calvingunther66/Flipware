#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    int pin;
} GpioPin;

void furi_delay_us(uint32_t microseconds);
