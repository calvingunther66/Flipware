#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    FuriHalSubGhzPathIsolate,
    FuriHalSubGhzPath433,
    FuriHalSubGhzPath315,
    FuriHalSubGhzPath868,
} FuriHalSubGhzPath;

void furi_hal_subghz_reset(void);
void furi_hal_subghz_idle(void);
void furi_hal_subghz_sleep(void);
void furi_hal_subghz_set_path(FuriHalSubGhzPath path);
bool furi_hal_subghz_is_frequency_valid(uint32_t value);
float furi_hal_subghz_get_rssi(void);
