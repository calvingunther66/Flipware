#pragma once

#include <stdint.h>

typedef struct FuriHalSpiBusHandle {
    int unused;
} FuriHalSpiBusHandle;

extern const FuriHalSpiBusHandle furi_hal_spi_bus_handle_subghz;

void furi_hal_spi_acquire(const FuriHalSpiBusHandle* handle);
void furi_hal_spi_release(const FuriHalSpiBusHandle* handle);
