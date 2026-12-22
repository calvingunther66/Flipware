#include "../subghz_i.h"
#include "../helpers/subghz_custom_event.h"

#include <stdio.h>

static const char* subghz_scene_plugins_mod_tag(SubGhzProtocolFlag modulation) {
    bool am = (modulation & SubGhzProtocolFlag_AM) != 0;
    bool fm = (modulation & SubGhzProtocolFlag_FM) != 0;
    if(am && fm) return "AM/FM";
    if(fm) return "FM";
    return "AM";
}

static const char* subghz_scene_plugins_status_text(SubGhzPluginStatus status) {
    switch(status) {
    case SubGhzPluginStatusLoaded:
        return "Loaded";
    case SubGhzPluginStatusDisabled:
        return "Off";
    case SubGhzPluginStatusLowHeap:
        return "Low RAM";
    case SubGhzPluginStatusMissing:
        return "Missing";
    case SubGhzPluginStatusIdle:
    default:
        return "Idle";
    }
}

static void subghz_scene_plugins_refresh(SubGhz* subghz) {
    VariableItemList* variable_item_list = subghz->variable_item_list;
    size_t loaded = subghz_txrx_plugins_get_loaded_count(subghz->txrx);
    size_t skipped = subghz_txrx_plugins_get_skipped_count(subghz->txrx);
    size_t free_kb = memmgr_get_free_heap() / 1024U;

    char header[32];
    snprintf(header, sizeof(header), "On:%zu Sk:%zu %zuK", loaded, skipped, free_kb);

    uint32_t initial_mask =
        scene_manager_get_scene_state(subghz->scene_manager, SubGhzScenePlugins);
    size_t count = subghz_txrx_plugins_get_bundle_count(subghz->txrx);
    for(size_t i = 0; i < count; i++) {
        VariableItem* item = variable_item_list_get(variable_item_list, i);
        if(!item) continue;
        bool disabled = subghz_txrx_plugins_is_bundle_disabled(subghz->txrx, i);
        bool was_disabled = (initial_mask & (UINT32_C(1) << i)) != 0;
        const char* text;
        if(disabled != was_disabled) {
            text = disabled ? "Off" : "Pending";
        } else {
            SubGhzPluginStatus status = subghz_txrx_plugins_get_bundle_status(subghz->txrx, i);
            text = subghz_scene_plugins_status_text(status);
        }
        variable_item_set_current_value_index(item, disabled ? 0 : 1);
        variable_item_set_current_value_text(item, text);
    }

    variable_item_list_set_header(variable_item_list, header);
}

static void subghz_scene_plugins_item_change_callback(VariableItem* item) {
    SubGhz* subghz = variable_item_get_context(item);
    view_dispatcher_send_custom_event(
        subghz->view_dispatcher, SubGhzCustomEventScenePluginsChanged);
}

static void subghz_scene_plugins_enter_callback(void* context, uint32_t index) {
    UNUSED(index);
    SubGhz* subghz = context;
    view_dispatcher_send_custom_event(
        subghz->view_dispatcher, SubGhzCustomEventScenePluginsToggle);
}

void subghz_scene_plugins_on_enter(void* context) {
    SubGhz* subghz = context;

    // Stop active RX/TX so plugin changes can reload active-modulation bundles on exit.
    subghz_txrx_stop(subghz->txrx);

    uint32_t initial_mask = subghz_txrx_plugins_get_disabled_mask(subghz->txrx);
    scene_manager_set_scene_state(subghz->scene_manager, SubGhzScenePlugins, initial_mask);

    VariableItemList* variable_item_list = subghz_get_variable_item_list(subghz);
    variable_item_list_reset(variable_item_list);

    size_t count = subghz_txrx_plugins_get_bundle_count(subghz->txrx);
    char label[32];
    for(size_t i = 0; i < count; i++) {
        const char* id = subghz_txrx_plugins_get_bundle_id(subghz->txrx, i);
        const char* mod = subghz_scene_plugins_mod_tag(
            subghz_txrx_plugins_get_bundle_modulation(subghz->txrx, i));
        snprintf(label, sizeof(label), "%s [%s]", id, mod);
        variable_item_list_add(
            variable_item_list, label, 2, subghz_scene_plugins_item_change_callback, subghz);
    }

    variable_item_list_set_enter_callback(
        variable_item_list, subghz_scene_plugins_enter_callback, subghz);

    subghz_scene_plugins_refresh(subghz);
    variable_item_list_set_selected_item(variable_item_list, 0);

    view_dispatcher_switch_to_view(subghz->view_dispatcher, SubGhzViewIdVariableItemList);
}

bool subghz_scene_plugins_on_event(void* context, SceneManagerEvent event) {
    SubGhz* subghz = context;
    bool consumed = false;

    if(event.type == SceneManagerEventTypeCustom) {
        if(event.event == SubGhzCustomEventScenePluginsChanged ||
           event.event == SubGhzCustomEventScenePluginsToggle) {
            uint8_t index = variable_item_list_get_selected_item_index(subghz->variable_item_list);
            size_t count = subghz_txrx_plugins_get_bundle_count(subghz->txrx);
            if(index < count) {
                bool disabled;
                if(event.event == SubGhzCustomEventScenePluginsToggle) {
                    disabled = !subghz_txrx_plugins_is_bundle_disabled(subghz->txrx, index);
                } else {
                    VariableItem* item = variable_item_list_get(subghz->variable_item_list, index);
                    disabled = item ? (variable_item_get_current_value_index(item) == 0) : false;
                }
                subghz_txrx_plugins_set_bundle_disabled_deferred(subghz->txrx, index, disabled);
                subghz_scene_plugins_refresh(subghz);
            }
            consumed = true;
        }
    }

    return consumed;
}

void subghz_scene_plugins_on_exit(void* context) {
    SubGhz* subghz = context;
    variable_item_list_set_selected_item(subghz->variable_item_list, 0);
    variable_item_list_reset(subghz->variable_item_list);
    subghz_release_lazy_view(subghz, SubGhzViewIdVariableItemList);

    uint32_t initial_mask =
        scene_manager_get_scene_state(subghz->scene_manager, SubGhzScenePlugins);
    subghz_txrx_plugins_commit_disabled(subghz->txrx, initial_mask);
}
