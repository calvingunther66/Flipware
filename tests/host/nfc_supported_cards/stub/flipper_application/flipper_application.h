#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <storage/storage.h>
#include <flipper_application/plugins/composite_resolver.h>

typedef struct FlipperApplication FlipperApplication;

typedef enum {
    FlipperApplicationPreloadStatusSuccess = 0,
    FlipperApplicationPreloadStatusInvalidFile = 1,
} FlipperApplicationPreloadStatus;

typedef enum {
    FlipperApplicationLoadStatusSuccess = 0,
    FlipperApplicationLoadStatusUnspecifiedError = 1,
} FlipperApplicationLoadStatus;

typedef struct {
    const char* appid;
    uint32_t ep_api_version;
    const void* entry_point;
} FlipperAppPluginDescriptor;

FlipperApplication*
    flipper_application_alloc(Storage* storage, const ElfApiInterface* api_interface);
void flipper_application_free(FlipperApplication* app);
FlipperApplicationPreloadStatus
    flipper_application_preload(FlipperApplication* app, const char* path);
bool flipper_application_is_plugin(FlipperApplication* app);
FlipperApplicationLoadStatus flipper_application_map_to_memory(FlipperApplication* app);
const FlipperAppPluginDescriptor*
    flipper_application_plugin_get_descriptor(FlipperApplication* app);
