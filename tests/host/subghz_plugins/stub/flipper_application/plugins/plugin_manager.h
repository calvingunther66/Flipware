#pragma once
#include <flipper_application/flipper_application.h>

typedef struct PluginManager PluginManager;

typedef enum {
    PluginManagerErrorNone = 0,
    PluginManagerErrorLoaderError = 1,
} PluginManagerError;

PluginManager* plugin_manager_alloc(
    const char* appid,
    uint32_t api_version,
    const ElfApiInterface* api_interface);
void plugin_manager_free(PluginManager* manager);
PluginManagerError plugin_manager_load_single(PluginManager* manager, const char* path);
uint32_t plugin_manager_get_count(PluginManager* manager);
const void* plugin_manager_get_ep(PluginManager* manager, uint32_t index);
