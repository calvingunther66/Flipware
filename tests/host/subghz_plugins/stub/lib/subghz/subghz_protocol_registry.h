#pragma once
#include <furi.h>
#include <lib/subghz/types.h>
#include <lib/subghz/registry.h>

#define SUBGHZ_PROTOCOL_PLUGIN_APP_ID      "subghz"
#define SUBGHZ_PROTOCOL_PLUGIN_API_VERSION 1

typedef struct {
    const SubGhzProtocol* const* items;
    size_t count;
} SubGhzProtocolPlugin;

extern const SubGhzProtocolRegistry subghz_protocol_registry;
