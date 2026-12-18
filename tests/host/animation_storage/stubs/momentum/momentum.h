#pragma once

#include <stdint.h>
#include <storage/storage.h>

#define ASSET_PACKS_NAME_LEN 32
#define ASSET_PACKS_PATH     EXT_PATH("asset_packs")

typedef struct {
    char asset_pack[ASSET_PACKS_NAME_LEN];
    uint32_t anim_speed;
} MomentumSettings;

extern MomentumSettings momentum_settings;
