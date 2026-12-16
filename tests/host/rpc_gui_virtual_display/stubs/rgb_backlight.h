#pragma once
#include <stdint.h>
#include <momentum/momentum.h>

typedef enum {
    RGBBacklightRainbowModeOff = 0,
} RGBBacklightRainbowMode;

RGBBacklightRainbowMode rgb_backlight_get_rainbow_mode(void);
void rgb_backlight_get_color(uint8_t index, RgbColor* color);
