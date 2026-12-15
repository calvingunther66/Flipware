#pragma once
#include <stdint.h>

typedef enum {
    ScreenColorModeCustom = 0,
    ScreenColorModeRgbBacklight = 1,
    ScreenColorModeRainbow = 2,
} ScreenColorMode;

typedef struct {
    uint8_t r;
    uint8_t g;
    uint8_t b;
} RgbColor;

typedef union {
    uint32_t value;
    struct {
        RgbColor rgb;
        uint8_t mode;
    };
} ScreenFrameColor;

typedef struct {
    ScreenFrameColor rpc_color_fg;
    ScreenFrameColor rpc_color_bg;
} MomentumSettings;

extern MomentumSettings momentum_settings;
