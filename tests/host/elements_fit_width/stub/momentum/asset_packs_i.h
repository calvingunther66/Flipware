#pragma once
#include <stdint.h>
#include <gui/canvas.h>
#include <gui/icon.h>

typedef struct {
    const uint8_t* fonts[FontTotalNumber];
    const CanvasFontParameters* font_params[FontTotalNumber];
} AssetPacks;

extern AssetPacks* asset_packs;

const Icon* asset_packs_swap_icon(const Icon* requested);
