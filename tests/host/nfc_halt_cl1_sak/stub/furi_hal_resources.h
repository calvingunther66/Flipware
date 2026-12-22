#pragma once

#include <stdbool.h>
#include <furi_hal_spi.h>

typedef struct {
    int pin;
} GpioPin;

extern const GpioPin gpio_spi_r_mosi;

static inline void furi_hal_gpio_write(const GpioPin* pin, bool state) {
    (void)pin;
    (void)state;
}
