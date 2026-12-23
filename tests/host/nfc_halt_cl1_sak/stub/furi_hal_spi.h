#pragma once

typedef void* FuriThreadId;
typedef struct FuriMutex FuriMutex;

typedef struct {
    int dummy;
} FuriHalSpiBusHandle;

extern const FuriHalSpiBusHandle furi_hal_spi_bus_handle_nfc;

static inline void furi_hal_spi_bus_handle_init(const FuriHalSpiBusHandle* handle) {
    (void)handle;
}

static inline void furi_hal_spi_bus_handle_deinit(const FuriHalSpiBusHandle* handle) {
    (void)handle;
}
