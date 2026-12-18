#pragma once

#include <stdint.h>
#include <stddef.h>
#include <gui/icon.h>

typedef enum {
    FontPrimary,
    FontSecondary,
    FontKeyboard,
    FontBigNumbers,
    FontBatteryPercent,

    FontTotalNumber,
} Font;

typedef struct {
    uint8_t leading_default;
    uint8_t leading_min;
    uint8_t height;
    uint8_t descender;
} CanvasFontParameters;
