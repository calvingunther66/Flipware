#pragma once

#include "registry.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SUBGHZ_PROTOCOL_PLUGIN_APP_ID      "subghz_protocol_plugin"
#define SUBGHZ_PROTOCOL_PLUGIN_API_VERSION 1

typedef struct {
    /** Protocols in feed order. Entries earlier in the list see a pulse first. */
    const SubGhzProtocol* const* items;
    size_t count;
} SubGhzProtocolPlugin;

extern const SubGhzProtocolRegistry subghz_protocol_registry;

typedef struct SubGhzProtocolDecoderBinRAW SubGhzProtocolDecoderBinRAW;

#ifdef __cplusplus
}
#endif
