#include "subghz_plugins.h"
#include "subghz_plugins_table.h"
#include "../plugins/subghz_protocol_plugin.h"

#include <furi.h>
#include <storage/storage.h>
#include <flipper_application/plugins/plugin_manager.h>
#include <loader/firmware_api/firmware_api.h>

#define TAG "SubGhzPlugins"

// Use EXT_PATH instead of APP_ASSETS_PATH so both subghz and subghz_add_manually
// resolve to /ext/apps_assets/subghz/plugins/.
#define SUBGHZ_PLUGINS_PATH_FORMAT       EXT_PATH("apps_assets/subghz/plugins/%s")
// One bundle id per line; bundles listed there are never loaded (saves RAM)
#define SUBGHZ_PLUGINS_DISABLED_FILE     EXT_PATH("subghz/assets/disabled_plugins.txt")
// Free heap left after loading bundles for receiving: the receiver's decoders, the worker and
// room for captures (more than SUBGHZ_HISTORY_FREE_HEAP) come out of it
#define SUBGHZ_PLUGINS_HEAP_RESERVE      (28 * 1024)
// The same for one bundle that a file or a captured signal asks for
#define SUBGHZ_PLUGINS_HEAP_RESERVE_ONE  (14 * 1024)
// Only the loaded sections are copied to RAM, about half of the file (measured on a device:
// ws1.fal is 25.8 KB and costs about 9 KB). This is a cheap check before loading; the real
// check is on the heap that is left after the load (see subghz_plugins_load_slot)
#define SUBGHZ_PLUGINS_HEAP_FILE_DIVISOR 2

typedef struct {
    PluginManager* manager;
    const SubGhzProtocolPlugin* plugin;
    bool loaded;
    bool rx_only; // loaded without its encoders
    bool wanted; // by the modulation, last time select() ran
    bool pinned; // loaded for a single protocol, stays until free
    bool disabled;
    bool built_in; // the firmware has these protocols: loading it costs nothing
    SubGhzPluginSkipReason skip_reason;
} SubGhzPluginSlot;

struct SubGhzPlugins {
    const SubGhzProtocolRegistry* base;
    SubGhzPluginSlot slots[SUBGHZ_PLUGIN_BUNDLES_MAX];
    SubGhzProtocolRegistry registry;
    const SubGhzProtocol** items;
    size_t skipped;
    SubGhzPluginsModulation last_modulation;
    SubGhzProtocolFlag last_band;
    bool has_selected;
    bool has_low_heap;
    size_t low_heap_free;
};

_Static_assert(SUBGHZ_PLUGIN_BUNDLES_MAX <= 32, "disabled bitmask requires <= 32 bundles");

static void subghz_plugins_read_disabled(SubGhzPlugins* instance) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    File* file = storage_file_alloc(storage);
    FuriString* text = furi_string_alloc();
    if(storage_file_open(file, SUBGHZ_PLUGINS_DISABLED_FILE, FSAM_READ, FSOM_OPEN_EXISTING)) {
        char buf[64];
        size_t read;
        while((read = storage_file_read(file, buf, sizeof(buf))) > 0) {
            for(size_t i = 0; i < read; i++) {
                furi_string_push_back(text, buf[i]);
            }
            if(furi_string_size(text) > 512) break;
        }
    }
    storage_file_free(file);
    furi_record_close(RECORD_STORAGE);

    for(size_t i = 0; i < subghz_plugin_bundle_count; i++) {
        const char* id = subghz_plugin_bundles[i].id;
        size_t pos = 0;
        const char* haystack = furi_string_get_cstr(text);
        size_t id_len = strlen(id);
        // Whole-word match: the id is bounded by the start, the end or whitespace
        while((pos = furi_string_search_str(text, id, pos)) != FURI_STRING_FAILURE) {
            bool start_ok = pos == 0 || haystack[pos - 1] <= ' ';
            bool end_ok = haystack[pos + id_len] <= ' ';
            if(start_ok && end_ok) {
                instance->slots[i].disabled = true;
                break;
            }
            pos += id_len;
        }
    }
    furi_string_free(text);
}

static bool subghz_plugins_find_bundle(const char* protocol_name, size_t* index) {
    for(size_t i = 0; i < subghz_plugin_bundle_count; i++) {
        const SubGhzPluginBundle* bundle = &subghz_plugin_bundles[i];
        for(size_t j = 0; j < bundle->protocol_count; j++) {
            if(strcmp(bundle->protocol_names[j], protocol_name) == 0) {
                *index = i;
                return true;
            }
        }
    }
    return false;
}

static bool subghz_plugins_is_in_built_in_bundle(SubGhzPlugins* instance, const char* name) {
    size_t index;
    return subghz_plugins_find_bundle(name, &index) && instance->slots[index].built_in;
}

static void subghz_plugins_rebuild_registry(SubGhzPlugins* instance) {
    // Room for all of them, also when some built-in bundles are not loaded
    const size_t base_count = subghz_protocol_registry_count(instance->base);
    size_t count = base_count;
    for(size_t i = 0; i < subghz_plugin_bundle_count; i++) {
        const SubGhzPluginSlot* slot = &instance->slots[i];
        if(slot->loaded && !slot->built_in) count += slot->plugin->count;
    }

    const SubGhzProtocol** items = malloc(count * sizeof(SubGhzProtocol*));
    size_t n = 0;
    for(size_t i = 0; i < base_count; i++) {
        const SubGhzProtocol* protocol = subghz_protocol_registry_get_by_index(instance->base, i);
        if(subghz_plugins_is_in_built_in_bundle(instance, protocol->name)) continue;
        items[n++] = protocol;
    }
    for(size_t i = 0; i < subghz_plugin_bundle_count; i++) {
        const SubGhzPluginSlot* slot = &instance->slots[i];
        if(!slot->loaded) continue;
        if(slot->built_in) {
            const SubGhzPluginBundle* bundle = &subghz_plugin_bundles[i];
            for(size_t j = 0; j < bundle->protocol_count; j++) {
                const SubGhzProtocol* protocol = subghz_protocol_registry_get_by_name(
                    instance->base, bundle->protocol_names[j]);
                if(protocol) items[n++] = protocol;
            }
        } else {
            for(size_t j = 0; j < slot->plugin->count; j++) {
                items[n++] = slot->plugin->items[j];
            }
        }
    }
    furi_check(n <= count);

    free(instance->items);
    instance->items = items;
    // SubGhzProtocolRegistry has const members, so it is replaced as a whole
    const SubGhzProtocolRegistry registry = {.items = items, .size = n};
    memcpy(&instance->registry, &registry, sizeof(registry));
}

static bool subghz_plugins_fits_in_heap(
    Storage* storage,
    const char* path,
    size_t reserve,
    SubGhzPluginSkipReason* reason) {
    FileInfo info;
    bool ok = storage_common_stat(storage, path, &info) == FSE_OK;
    if(!ok) {
        FURI_LOG_W(TAG, "%s is missing", path);
        *reason = SubGhzPluginSkipReasonMissing;
        return false;
    }
    size_t need = info.size / SUBGHZ_PLUGINS_HEAP_FILE_DIVISOR + reserve;
    if(memmgr_get_free_heap() < need || memmgr_heap_get_max_free_block() < (reserve - 4096U)) {
        FURI_LOG_W(
            TAG,
            "Not enough memory for %s: %zu free (max block %zu), %zu needed",
            path,
            memmgr_get_free_heap(),
            memmgr_heap_get_max_free_block(),
            need);
        *reason = SubGhzPluginSkipReasonLowHeap;
        return false;
    }
    *reason = SubGhzPluginSkipReasonNone;
    return true;
}

static bool subghz_plugins_load_slot(
    SubGhzPlugins* instance,
    Storage* storage,
    size_t index,
    bool rx_only,
    size_t reserve) {
    SubGhzPluginSlot* slot = &instance->slots[index];
    furi_assert(!slot->loaded);

    if(slot->built_in) {
        slot->loaded = true;
        slot->rx_only = false;
        slot->skip_reason = SubGhzPluginSkipReasonNone;
        return true;
    }

    const SubGhzPluginBundle* bundle = &subghz_plugin_bundles[index];
    rx_only = rx_only && bundle->file_rx;
    FuriString* path = furi_string_alloc_printf(
        SUBGHZ_PLUGINS_PATH_FORMAT, rx_only ? bundle->file_rx : bundle->file);
    bool loaded = false;
    SubGhzPluginSkipReason skip_reason = SubGhzPluginSkipReasonNone;
    do {
        if(!subghz_plugins_fits_in_heap(
               storage, furi_string_get_cstr(path), reserve, &skip_reason)) {
            break;
        }

        slot->manager = plugin_manager_alloc(
            SUBGHZ_PROTOCOL_PLUGIN_APP_ID,
            SUBGHZ_PROTOCOL_PLUGIN_API_VERSION,
            firmware_api_interface);
        PluginManagerError error =
            plugin_manager_load_single(slot->manager, furi_string_get_cstr(path));
        if(error != PluginManagerErrorNone) {
            FURI_LOG_E(TAG, "Failed to load %s (error %d)", furi_string_get_cstr(path), error);
            skip_reason = (memmgr_get_free_heap() < reserve) ? SubGhzPluginSkipReasonLowHeap :
                                                               SubGhzPluginSkipReasonMissing;
            break;
        }
        slot->plugin = plugin_manager_get_ep(slot->manager, 0);
        if(!slot->plugin || slot->plugin->count == 0) {
            skip_reason = SubGhzPluginSkipReasonMissing;
            break;
        }
        // The estimate above can be off, so the heap that is really left decides
        if(memmgr_get_free_heap() < reserve) {
            FURI_LOG_W(
                TAG,
                "%s left only %zu bytes of heap, unloading it",
                bundle->id,
                memmgr_get_free_heap());
            skip_reason = SubGhzPluginSkipReasonLowHeap;
            break;
        }
        loaded = true;
    } while(false);

    if(loaded) {
        slot->loaded = true;
        slot->rx_only = rx_only;
        slot->skip_reason = SubGhzPluginSkipReasonNone;
        FURI_LOG_I(
            TAG,
            "Loaded %s%s: %zu protocols, %zu bytes heap left",
            bundle->id,
            rx_only ? " (receive)" : "",
            slot->plugin->count,
            memmgr_get_free_heap());
    } else {
        if(slot->manager) plugin_manager_free(slot->manager);
        slot->manager = NULL;
        slot->plugin = NULL;
        slot->skip_reason = skip_reason;
    }
    furi_string_free(path);
    return loaded;
}

static void subghz_plugins_unload_slot(SubGhzPluginSlot* slot) {
    if(slot->manager) plugin_manager_free(slot->manager);
    slot->manager = NULL;
    slot->plugin = NULL;
    slot->loaded = false;
    slot->pinned = false;
}

SubGhzPlugins* subghz_plugins_alloc(const SubGhzProtocolRegistry* base) {
    furi_check(base);
    furi_check(subghz_plugin_bundle_count <= SUBGHZ_PLUGIN_BUNDLES_MAX);
    SubGhzPlugins* instance = malloc(sizeof(SubGhzPlugins));
    memset(instance, 0, sizeof(SubGhzPlugins));
    instance->base = base;
    for(size_t i = 0; i < subghz_plugin_bundle_count; i++) {
        instance->slots[i].built_in = subghz_protocol_registry_get_by_name(
                                          base, subghz_plugin_bundles[i].protocol_names[0]) !=
                                      NULL;
    }
    subghz_plugins_read_disabled(instance);
    subghz_plugins_rebuild_registry(instance);
    return instance;
}

void subghz_plugins_free(SubGhzPlugins* instance) {
    furi_check(instance);
    for(size_t i = 0; i < subghz_plugin_bundle_count; i++) {
        subghz_plugins_unload_slot(&instance->slots[i]);
    }
    free(instance->items);
    free(instance);
}

SubGhzPluginsModulation subghz_plugins_modulation_for_preset(const char* preset_name) {
    // Built-in presets are AM270, AM650, FM238, FM476, FM12K. Custom ones in setting_user are
    // named after their modulation, 2FSK/GFSK/MSK being frequency modulated.
    if(preset_name &&
       (strstr(preset_name, "FM") || strstr(preset_name, "FSK") || strstr(preset_name, "MSK"))) {
        return SubGhzPluginsModulationFM;
    }
    return SubGhzPluginsModulationAM;
}

SubGhzProtocolFlag subghz_plugins_band(uint32_t frequency) {
    if(frequency == 0) {
        return SubGhzProtocolFlag_315 | SubGhzProtocolFlag_433 | SubGhzProtocolFlag_868;
    }
    if(frequency < 430000000) return SubGhzProtocolFlag_315;
    if(frequency < 500000000) return SubGhzProtocolFlag_433;
    return SubGhzProtocolFlag_868;
}

bool subghz_plugins_select(
    SubGhzPlugins* instance,
    SubGhzPluginsModulation modulation,
    uint32_t frequency) {
    furi_check(instance);
    const SubGhzProtocolFlag wanted_flag =
        modulation == SubGhzPluginsModulationFM ? SubGhzProtocolFlag_FM : SubGhzProtocolFlag_AM;
    const SubGhzProtocolFlag band = subghz_plugins_band(frequency);
    const bool selection_changed = !instance->has_selected ||
                                   (modulation != instance->last_modulation) ||
                                   (band != instance->last_band);
    // A bundle for another band only gives way when one for this band could not be loaded
    const bool make_room = instance->has_selected && band != instance->last_band &&
                           instance->has_low_heap;
    bool changed = false;
    bool unloaded_any = false;
    instance->skipped = 0;

    // Unload first, so the memory is there for the ones to come
    for(size_t i = 0; i < subghz_plugin_bundle_count; i++) {
        SubGhzPluginSlot* slot = &instance->slots[i];
        slot->wanted = (subghz_plugin_bundles[i].modulation & wanted_flag) != 0;
        const bool out_of_band = (subghz_plugin_bundles[i].bands & band) == 0;
        const bool with_encoders = subghz_plugin_bundles[i].file_rx && !slot->rx_only &&
                                   !slot->built_in;
        if(slot->loaded && !slot->pinned &&
           (!slot->wanted || slot->disabled || with_encoders || (make_room && out_of_band))) {
            subghz_plugins_unload_slot(slot);
            unloaded_any = true;
            changed = true;
        }
        if(slot->loaded) {
            slot->skip_reason = SubGhzPluginSkipReasonNone;
        } else if(!slot->wanted && slot->skip_reason != SubGhzPluginSkipReasonMissing) {
            slot->skip_reason = SubGhzPluginSkipReasonNone;
        }
    }

    const bool reprobe_low_heap =
        selection_changed || unloaded_any ||
        (instance->has_low_heap && memmgr_get_free_heap() > instance->low_heap_free);
    bool any_low_heap = false;
    Storage* storage = NULL;
    // Bundles for this band first, then the others
    for(size_t n = 0; n < subghz_plugin_bundle_count * 2; n++) {
        const size_t i = n % subghz_plugin_bundle_count;
        const bool out_of_band = (subghz_plugin_bundles[i].bands & band) == 0;
        if(out_of_band != (n >= subghz_plugin_bundle_count)) continue;
        SubGhzPluginSlot* slot = &instance->slots[i];
        if(!slot->wanted || slot->loaded) continue;
        if(slot->disabled) {
            slot->skip_reason = SubGhzPluginSkipReasonDisabled;
            continue;
        }
        if(slot->skip_reason == SubGhzPluginSkipReasonMissing) {
            instance->skipped++;
            continue;
        }
        if(slot->skip_reason == SubGhzPluginSkipReasonLowHeap && !reprobe_low_heap) {
            instance->skipped++;
            any_low_heap = true;
            continue;
        }
        if(!storage) {
            storage = furi_record_open(RECORD_STORAGE);
        }
        if(!subghz_plugins_load_slot(instance, storage, i, true, SUBGHZ_PLUGINS_HEAP_RESERVE)) {
            instance->skipped++;
            if(slot->skip_reason == SubGhzPluginSkipReasonLowHeap) {
                any_low_heap = true;
            }
        } else {
            changed = true;
        }
    }
    if(storage) {
        furi_record_close(RECORD_STORAGE);
    }
    instance->has_low_heap = any_low_heap;
    instance->low_heap_free = any_low_heap ? memmgr_get_free_heap() : 0;
    instance->last_modulation = modulation;
    instance->last_band = band;
    instance->has_selected = true;
    if(changed) subghz_plugins_rebuild_registry(instance);
    return changed;
}

void subghz_plugins_unpin(SubGhzPlugins* instance) {
    furi_check(instance);
    for(size_t i = 0; i < subghz_plugin_bundle_count; i++) {
        SubGhzPluginSlot* slot = &instance->slots[i];
        if(!slot->pinned) continue;
        slot->pinned = false;
        // Loaded again, without the encoders, if it is wanted
        if(slot->loaded) instance->has_selected = false;
    }
}

bool subghz_plugins_is_selected(
    SubGhzPlugins* instance,
    SubGhzPluginsModulation modulation,
    uint32_t frequency) {
    furi_check(instance);
    if(!instance->has_selected || modulation != instance->last_modulation) return false;
    // With every bundle loaded there is nothing to gain from another order
    return !instance->has_low_heap || subghz_plugins_band(frequency) == instance->last_band;
}

void subghz_plugins_invalidate(SubGhzPlugins* instance) {
    furi_check(instance);
    instance->has_selected = false;
}

bool subghz_plugins_unload_all(SubGhzPlugins* instance) {
    furi_check(instance);
    bool changed = false;
    for(size_t i = 0; i < subghz_plugin_bundle_count; i++) {
        SubGhzPluginSlot* slot = &instance->slots[i];
        if(slot->loaded) changed = true;
        subghz_plugins_unload_slot(slot);
        if(slot->skip_reason == SubGhzPluginSkipReasonLowHeap) {
            slot->skip_reason = SubGhzPluginSkipReasonNone;
        }
    }
    instance->skipped = 0;
    instance->has_low_heap = false;
    instance->has_selected = false;
    if(changed) subghz_plugins_rebuild_registry(instance);
    return changed;
}

bool subghz_plugins_protocol_needs_load(
    SubGhzPlugins* instance,
    const char* protocol_name,
    bool to_send) {
    furi_check(instance);
    furi_check(protocol_name);
    size_t index;
    if(!subghz_plugins_find_bundle(protocol_name, &index)) return false;
    const SubGhzPluginSlot* slot = &instance->slots[index];
    return !slot->loaded || (to_send && slot->rx_only);
}

bool subghz_plugins_ensure_protocol(
    SubGhzPlugins* instance,
    const char* protocol_name,
    bool to_send) {
    furi_check(instance);
    if(!subghz_plugins_protocol_needs_load(instance, protocol_name, to_send)) return false;
    size_t index;
    if(!subghz_plugins_find_bundle(protocol_name, &index)) return false;
    SubGhzPluginSlot* slot = &instance->slots[index];
    subghz_plugins_unload_slot(slot);
    // Opening a file is an explicit ask: load it even if the bundle was disabled
    Storage* storage = furi_record_open(RECORD_STORAGE);
    bool loaded =
        subghz_plugins_load_slot(instance, storage, index, false, SUBGHZ_PLUGINS_HEAP_RESERVE_ONE);
    bool evicted = false;
    if(!loaded && slot->skip_reason == SubGhzPluginSkipReasonLowHeap) {
        // The bundles loaded for receiving give way, the next select() brings them back
        for(size_t i = 0; i < subghz_plugin_bundle_count; i++) {
            if(!instance->slots[i].loaded || instance->slots[i].pinned) continue;
            subghz_plugins_unload_slot(&instance->slots[i]);
            evicted = true;
        }
        if(evicted) {
            instance->has_selected = false;
            loaded = subghz_plugins_load_slot(
                instance, storage, index, false, SUBGHZ_PLUGINS_HEAP_RESERVE_ONE);
        }
    }
    furi_record_close(RECORD_STORAGE);
    slot->pinned = loaded;
    subghz_plugins_rebuild_registry(instance);
    return true;
}

const SubGhzProtocolRegistry* subghz_plugins_get_registry(SubGhzPlugins* instance) {
    furi_check(instance);
    return &instance->registry;
}

size_t subghz_plugins_loaded_count(SubGhzPlugins* instance) {
    furi_check(instance);
    size_t n = 0;
    for(size_t i = 0; i < subghz_plugin_bundle_count; i++) {
        if(instance->slots[i].loaded) n++;
    }
    return n;
}

size_t subghz_plugins_skipped_count(SubGhzPlugins* instance) {
    furi_check(instance);
    return instance->skipped;
}

size_t subghz_plugins_bundle_count(void) {
    return subghz_plugin_bundle_count;
}

const char* subghz_plugins_get_bundle_id(size_t index) {
    furi_check(index < subghz_plugin_bundle_count);
    return subghz_plugin_bundles[index].id;
}

SubGhzProtocolFlag subghz_plugins_get_bundle_modulation(size_t index) {
    furi_check(index < subghz_plugin_bundle_count);
    return subghz_plugin_bundles[index].modulation;
}

bool subghz_plugins_is_bundle_disabled(SubGhzPlugins* instance, size_t index) {
    furi_check(instance);
    furi_check(index < subghz_plugin_bundle_count);
    return instance->slots[index].disabled;
}

void subghz_plugins_set_bundle_disabled(SubGhzPlugins* instance, size_t index, bool disabled) {
    furi_check(instance);
    furi_check(index < subghz_plugin_bundle_count);
    instance->slots[index].disabled = disabled;
}

uint32_t subghz_plugins_get_disabled_mask(SubGhzPlugins* instance) {
    furi_check(instance);
    uint32_t mask = 0;
    for(size_t i = 0; i < subghz_plugin_bundle_count; i++) {
        if(instance->slots[i].disabled) {
            mask |= (UINT32_C(1) << i);
        }
    }
    return mask;
}

void subghz_plugins_apply_disabled_changes(SubGhzPlugins* instance, uint32_t changed_mask) {
    furi_check(instance);
    for(size_t i = 0; i < subghz_plugin_bundle_count; i++) {
        if((changed_mask & (UINT32_C(1) << i)) == 0) continue;
        SubGhzPluginSlot* slot = &instance->slots[i];
        if(slot->disabled) {
            if(!slot->loaded) {
                slot->skip_reason = SubGhzPluginSkipReasonDisabled;
            }
        } else if(
            slot->skip_reason == SubGhzPluginSkipReasonDisabled ||
            slot->skip_reason == SubGhzPluginSkipReasonMissing) {
            slot->skip_reason = SubGhzPluginSkipReasonNone;
        }
    }
}

SubGhzPluginStatus subghz_plugins_get_bundle_status(SubGhzPlugins* instance, size_t index) {
    furi_check(instance);
    furi_check(index < subghz_plugin_bundle_count);
    const SubGhzPluginSlot* slot = &instance->slots[index];
    if(slot->loaded) return SubGhzPluginStatusLoaded;
    if(slot->disabled) return SubGhzPluginStatusDisabled;
    if(slot->skip_reason == SubGhzPluginSkipReasonLowHeap) return SubGhzPluginStatusLowHeap;
    if(slot->skip_reason == SubGhzPluginSkipReasonMissing) return SubGhzPluginStatusMissing;
    return SubGhzPluginStatusIdle;
}

bool subghz_plugins_save_disabled(SubGhzPlugins* instance) {
    furi_check(instance);
    bool any_disabled = false;
    for(size_t i = 0; i < subghz_plugin_bundle_count; i++) {
        if(instance->slots[i].disabled) {
            any_disabled = true;
            break;
        }
    }

    Storage* storage = furi_record_open(RECORD_STORAGE);
    bool ok = true;
    if(!any_disabled) {
        if(storage_file_exists(storage, SUBGHZ_PLUGINS_DISABLED_FILE)) {
            ok = storage_simply_remove(storage, SUBGHZ_PLUGINS_DISABLED_FILE);
        }
    } else {
        storage_simply_mkdir(storage, EXT_PATH("subghz"));
        storage_simply_mkdir(storage, EXT_PATH("subghz/assets"));
        File* file = storage_file_alloc(storage);
        if(storage_file_open(file, SUBGHZ_PLUGINS_DISABLED_FILE, FSAM_WRITE, FSOM_CREATE_ALWAYS)) {
            for(size_t i = 0; i < subghz_plugin_bundle_count; i++) {
                if(!instance->slots[i].disabled) continue;
                const char* id = subghz_plugin_bundles[i].id;
                size_t len = strlen(id);
                if(storage_file_write(file, id, len) != len ||
                   storage_file_write(file, "\n", 1) != 1) {
                    ok = false;
                    break;
                }
            }
        } else {
            ok = false;
        }
        storage_file_close(file);
        storage_file_free(file);
    }
    furi_record_close(RECORD_STORAGE);
    return ok;
}
