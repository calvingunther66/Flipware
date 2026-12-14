#pragma once
#include <furi.h>
#include <storage/storage.h>

typedef struct ElfApiInterface ElfApiInterface;
extern const ElfApiInterface* const firmware_api_interface;

typedef struct {
    const char* appid;
    uint32_t ep_api_version;
    const void* entry_point;
} FlipperAppPluginDescriptor;

typedef struct FlipperApplication FlipperApplication;

FlipperApplication* flipper_application_alloc(Storage* storage, const ElfApiInterface* api);
int flipper_application_preload(FlipperApplication* app, const char* path);
void flipper_application_free(FlipperApplication* app);
