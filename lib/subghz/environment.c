#include "environment.h"
#include "registry.h"
#include "subghz_protocol_registry.h"

#include <flipper_application/plugins/plugin_manager.h>
#include <loader/firmware_api/firmware_api.h>
#include <storage/storage.h>
#include <string.h>

#define TAG                             "SubGhzEnvPlugins"
#define SUBGHZ_ENV_PLUGINS_DIR          EXT_PATH("apps_assets/subghz/plugins")
#define SUBGHZ_ENV_PLUGINS_HEAP_RESERVE (12 * 1024)
#define SUBGHZ_ENV_PLUGINS_FILE_DIVISOR 2

typedef struct {
    PluginManager* manager;
    const SubGhzProtocol** items;
    SubGhzProtocolRegistry registry;
} SubGhzEnvironmentPlugins;

struct SubGhzEnvironment {
    SubGhzKeystore* keystore;
    const SubGhzProtocolRegistry* protocol_registry;
    const char* nice_flor_s_rainbow_table_file_name;
    const char* alutech_at_4n_rainbow_table_file_name;
    const char* mfname;
    uint8_t kl_type;
    SubGhzEnvironmentPlugins* plugins;
};

SubGhzEnvironment* subghz_environment_alloc(void) {
    SubGhzEnvironment* instance = malloc(sizeof(SubGhzEnvironment));

    instance->keystore = subghz_keystore_alloc();
    instance->protocol_registry = NULL;
    instance->nice_flor_s_rainbow_table_file_name = NULL;
    instance->alutech_at_4n_rainbow_table_file_name = NULL;
    instance->mfname = "";
    instance->kl_type = 0;
    instance->plugins = NULL;

    return instance;
}

void subghz_environment_free(SubGhzEnvironment* instance) {
    furi_check(instance);

    subghz_environment_unload_plugins(instance);
    instance->protocol_registry = NULL;
    instance->nice_flor_s_rainbow_table_file_name = NULL;
    instance->alutech_at_4n_rainbow_table_file_name = NULL;
    subghz_keystore_free(instance->keystore);

    free(instance);
}

bool subghz_environment_load_keystore(SubGhzEnvironment* instance, const char* filename) {
    furi_check(instance);

    return subghz_keystore_load(instance->keystore, filename);
}

SubGhzKeystore* subghz_environment_get_keystore(SubGhzEnvironment* instance) {
    furi_check(instance);

    return instance->keystore;
}

void subghz_environment_set_came_atomo_rainbow_table_file_name(
    SubGhzEnvironment* instance,
    const char* filename) {
    UNUSED(instance);
    UNUSED(filename);
    // Do nothing :)
    return;
}

const char*
    subghz_environment_get_came_atomo_rainbow_table_file_name(SubGhzEnvironment* instance) {
    UNUSED(instance);
    // No table, sorry
    return "";
}

void subghz_environment_set_alutech_at_4n_rainbow_table_file_name(
    SubGhzEnvironment* instance,
    const char* filename) {
    furi_check(instance);

    instance->alutech_at_4n_rainbow_table_file_name = filename;
}

const char*
    subghz_environment_get_alutech_at_4n_rainbow_table_file_name(SubGhzEnvironment* instance) {
    furi_check(instance);

    return instance->alutech_at_4n_rainbow_table_file_name;
}

void subghz_environment_set_nice_flor_s_rainbow_table_file_name(
    SubGhzEnvironment* instance,
    const char* filename) {
    furi_check(instance);

    instance->nice_flor_s_rainbow_table_file_name = filename;
}

const char*
    subghz_environment_get_nice_flor_s_rainbow_table_file_name(SubGhzEnvironment* instance) {
    furi_check(instance);

    return instance->nice_flor_s_rainbow_table_file_name;
}

void subghz_environment_set_protocol_registry(
    SubGhzEnvironment* instance,
    const SubGhzProtocolRegistry* protocol_registry_items) {
    furi_check(instance);
    const SubGhzProtocolRegistry* protocol_registry = protocol_registry_items;
    instance->protocol_registry = protocol_registry;
}

const SubGhzProtocolRegistry*
    subghz_environment_get_protocol_registry(SubGhzEnvironment* instance) {
    furi_check(instance);
    furi_check(instance->protocol_registry);
    return instance->protocol_registry;
}

const char*
    subghz_environment_get_protocol_name_registry(SubGhzEnvironment* instance, size_t idx) {
    furi_check(instance);
    furi_check(instance->protocol_registry);
    const SubGhzProtocol* protocol =
        subghz_protocol_registry_get_by_index(instance->protocol_registry, idx);
    if(protocol != NULL) {
        return protocol->name;
    } else {
        return NULL;
    }
}

void subghz_environment_reset_keeloq(SubGhzEnvironment* instance) {
    furi_assert(instance);

    subghz_keystore_reset_kl(instance->keystore);
}

// Protocol bundles only, and of those not the receive-only builds ("_rx") the app also has
static bool subghz_environment_is_bundle(const char* name) {
    size_t len = strlen(name);
    return len > 7 && strncmp(name, "subghz_plugin_", 14) == 0 &&
           strcmp(name + len - 4, ".fal") == 0 && strcmp(name + len - 7, "_rx.fal") != 0;
}

static void subghz_environment_ensure_plugin_assets(Storage* storage) {
    const char* fap_path = EXT_PATH("apps/Sub-GHz/subghz.fap");
    if(!storage_file_exists(storage, fap_path)) return;

    FlipperApplication* app = flipper_application_alloc(storage, firmware_api_interface);
    flipper_application_preload(app, fap_path);
    flipper_application_free(app);
}

void subghz_environment_unload_plugins(SubGhzEnvironment* instance) {
    furi_check(instance);

    if(!instance->plugins) return;

    if(instance->protocol_registry == &instance->plugins->registry) {
        instance->protocol_registry = &subghz_protocol_registry;
    }
    if(instance->plugins->manager) {
        plugin_manager_free(instance->plugins->manager);
    }
    free(instance->plugins->items);
    free(instance->plugins);
    instance->plugins = NULL;
}

static size_t subghz_environment_scan_plugin_dir(Storage* storage, char*** out_names) {
    File* dir = storage_file_alloc(storage);
    char** names = NULL;
    size_t name_count = 0;
    size_t name_cap = 0;

    if(storage_dir_open(dir, SUBGHZ_ENV_PLUGINS_DIR)) {
        char buf[128];
        while(storage_dir_read(dir, NULL, buf, sizeof(buf))) {
            if(!subghz_environment_is_bundle(buf)) continue;
            if(name_count == name_cap) {
                size_t new_cap = name_cap ? name_cap * 2 : 8;
                names = realloc(names, new_cap * sizeof(char*));
                name_cap = new_cap;
            }
            size_t len = strlen(buf);
            char* copy = malloc(len + 1);
            memcpy(copy, buf, len + 1);
            names[name_count++] = copy;
        }
        storage_dir_close(dir);
    }
    storage_file_free(dir);
    *out_names = names;
    return name_count;
}

// A firmware that has the protocols of the first bundle has all of them, so none is needed
static bool subghz_environment_is_built_in(PluginManager* manager) {
    const SubGhzProtocolPlugin* first = plugin_manager_get_ep(manager, 0);
    return first && first->count &&
           subghz_protocol_registry_get_by_name(&subghz_protocol_registry, first->items[0]->name);
}

bool subghz_environment_load_plugins(SubGhzEnvironment* instance) {
    furi_check(instance);

    subghz_environment_unload_plugins(instance);
    instance->protocol_registry = &subghz_protocol_registry;

    // Princeton is in a bundle. The library in the module slot has those of every bundle, see
    // applications/main/subghz/plugins/slot_registry.c
    if(subghz_protocol_registry_get_by_name(&subghz_protocol_registry, "Princeton")) {
        return true;
    }

    Storage* storage = furi_record_open(RECORD_STORAGE);
    char** names = NULL;
    size_t name_count = subghz_environment_scan_plugin_dir(storage, &names);
    if(name_count == 0) {
        free(names);
        names = NULL;
        subghz_environment_ensure_plugin_assets(storage);
        name_count = subghz_environment_scan_plugin_dir(storage, &names);
    }

    if(name_count == 0) {
        FURI_LOG_I(TAG, "Plugin directory missing: %s", SUBGHZ_ENV_PLUGINS_DIR);
        free(names);
        furi_record_close(RECORD_STORAGE);
        return false;
    }

    // Sort lexicographically so remotes* load before ws* and ws1 before ws2/ws3
    for(size_t i = 1; i < name_count; i++) {
        char* key = names[i];
        size_t j = i;
        while(j > 0 && strcmp(names[j - 1], key) > 0) {
            names[j] = names[j - 1];
            j--;
        }
        names[j] = key;
    }

    SubGhzEnvironmentPlugins* plugins = malloc(sizeof(SubGhzEnvironmentPlugins));
    memset(plugins, 0, sizeof(SubGhzEnvironmentPlugins));
    plugins->manager = plugin_manager_alloc(
        SUBGHZ_PROTOCOL_PLUGIN_APP_ID, SUBGHZ_PROTOCOL_PLUGIN_API_VERSION, firmware_api_interface);

    FuriString* path = furi_string_alloc();
    for(size_t i = 0; i < name_count; i++) {
        furi_string_printf(path, "%s/%s", SUBGHZ_ENV_PLUGINS_DIR, names[i]);
        FileInfo info;
        if(storage_common_stat(storage, furi_string_get_cstr(path), &info) == FSE_OK) {
            size_t need =
                info.size / SUBGHZ_ENV_PLUGINS_FILE_DIVISOR + SUBGHZ_ENV_PLUGINS_HEAP_RESERVE;
            if(memmgr_get_free_heap() >= need) {
                PluginManagerError err =
                    plugin_manager_load_single(plugins->manager, furi_string_get_cstr(path));
                if(err != PluginManagerErrorNone) {
                    FURI_LOG_W(TAG, "Failed to load %s (err %d)", names[i], err);
                } else if(memmgr_get_free_heap() < SUBGHZ_ENV_PLUGINS_HEAP_RESERVE) {
                    FURI_LOG_W(TAG, "Heap reserve reached after %s", names[i]);
                    free(names[i]);
                    for(size_t k = i + 1; k < name_count; k++) {
                        free(names[k]);
                    }
                    break;
                } else if(subghz_environment_is_built_in(plugins->manager)) {
                    for(size_t k = i; k < name_count; k++) {
                        free(names[k]);
                    }
                    plugin_manager_free(plugins->manager);
                    plugins->manager = NULL;
                    break;
                }
            } else {
                FURI_LOG_W(
                    TAG,
                    "Skipping %s: %zu free, %zu needed",
                    names[i],
                    memmgr_get_free_heap(),
                    need);
            }
        }
        free(names[i]);
    }
    furi_string_free(path);
    free(names);
    furi_record_close(RECORD_STORAGE);

    uint32_t loaded = plugins->manager ? plugin_manager_get_count(plugins->manager) : 0;
    if(loaded == 0) {
        if(plugins->manager) plugin_manager_free(plugins->manager);
        free(plugins);
        return false;
    }

    size_t total = subghz_protocol_registry_count(&subghz_protocol_registry);
    for(uint32_t i = 0; i < loaded; i++) {
        const SubGhzProtocolPlugin* ep = plugin_manager_get_ep(plugins->manager, i);
        if(ep) total += ep->count;
    }

    plugins->items = malloc(total * sizeof(const SubGhzProtocol*));
    size_t n = 0;
    for(size_t i = 0; i < subghz_protocol_registry_count(&subghz_protocol_registry); i++) {
        plugins->items[n++] = subghz_protocol_registry_get_by_index(&subghz_protocol_registry, i);
    }
    for(uint32_t i = 0; i < loaded; i++) {
        const SubGhzProtocolPlugin* ep = plugin_manager_get_ep(plugins->manager, i);
        if(!ep) continue;
        for(size_t j = 0; j < ep->count; j++) {
            plugins->items[n++] = ep->items[j];
        }
    }
    furi_check(n == total);

    const SubGhzProtocolRegistry reg = {.items = plugins->items, .size = total};
    memcpy(&plugins->registry, &reg, sizeof(reg));
    instance->plugins = plugins;
    instance->protocol_registry = &plugins->registry;

    FURI_LOG_I(TAG, "Loaded %lu plugin bundles (%zu protocols)", loaded, total);
    return true;
}
