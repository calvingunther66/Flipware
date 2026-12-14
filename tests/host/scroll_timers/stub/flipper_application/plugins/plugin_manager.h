#pragma once
#include <furi.h>
#include <stdint.h>
typedef struct ElfApiInterface ElfApiInterface;
extern const ElfApiInterface* firmware_api_interface;
typedef struct PluginManager PluginManager;
typedef enum {
    PluginManagerErrorNone = 0,
    PluginManagerErrorLoaderError,
} PluginManagerError;
PluginManager* plugin_manager_alloc(
    const char* application_id,
    uint32_t api_version,
    const ElfApiInterface* api_interface);
void plugin_manager_free(PluginManager* manager);
PluginManagerError plugin_manager_load_single(PluginManager* manager, const char* path);
uint32_t plugin_manager_get_count(PluginManager* manager);
const void* plugin_manager_get_ep(PluginManager* manager, uint32_t index);
