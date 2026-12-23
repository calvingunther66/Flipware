#pragma once

#include <stdint.h>
#include <storage/storage.h>

typedef struct ElfApiInterface ElfApiInterface;

typedef struct {
    const char* appid;
    uint32_t ep_api_version;
    const void* entry_point;
} FlipperAppPluginDescriptor;
