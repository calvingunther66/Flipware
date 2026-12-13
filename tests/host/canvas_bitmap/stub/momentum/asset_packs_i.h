#pragma once

#include <gui/canvas.h>

typedef struct {
    const uint8_t* fonts[FontTotalNumber];
    const CanvasFontParameters* font_params[FontTotalNumber];
} AssetPacks;

extern AssetPacks* asset_packs;

static inline const Icon* asset_packs_swap_icon(const Icon* icon) {
    return icon;
}
