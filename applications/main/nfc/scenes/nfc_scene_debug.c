#include "../nfc_app_i.h"

enum DebugMenuIndex {
    DebugMenuIndexField,
    DebugMenuIndexEmuTrace,
    DebugMenuIndexTraceDir,
};

static const char* const emu_trace_text[NfcTraceModeNum] = {
    [NfcTraceModeOff] = "OFF",
    [NfcTraceModeOn] = "ON",
    [NfcTraceModeWithParity] = "+Parity",
};

static void nfc_scene_debug_emu_trace_changed(VariableItem* item) {
    NfcApp* nfc = variable_item_get_context(item);
    uint8_t index = variable_item_get_current_value_index(item);
    if(index < NfcTraceModeNum) {
        nfc->emu_trace_mode = (NfcTraceMode)index;
        variable_item_set_current_value_text(item, emu_trace_text[index]);
    }
}

static void nfc_scene_debug_enter_callback(void* context, uint32_t index) {
    NfcApp* nfc = context;
    view_dispatcher_send_custom_event(nfc->view_dispatcher, index);
}

void nfc_scene_debug_on_enter(void* context) {
    NfcApp* nfc = context;
    VariableItemList* var_item_list = nfc->variable_item_list;

    variable_item_list_reset(var_item_list);
    variable_item_list_set_enter_callback(var_item_list, nfc_scene_debug_enter_callback, nfc);

    variable_item_list_add(var_item_list, "Field", 0, NULL, nfc);

    VariableItem* trace_item = variable_item_list_add(
        var_item_list, "Emu Trace", NfcTraceModeNum, nfc_scene_debug_emu_trace_changed, nfc);
    variable_item_set_current_value_index(trace_item, nfc->emu_trace_mode);
    variable_item_set_current_value_text(trace_item, emu_trace_text[nfc->emu_trace_mode]);

    VariableItem* trace_dir = variable_item_list_add(var_item_list, "Trace Dir", 1, NULL, nfc);
    variable_item_set_current_value_index(trace_dir, 0);
    variable_item_set_current_value_text(trace_dir, NFC_TRACE_EXPORT_FOLDER);

    variable_item_list_set_selected_item(
        var_item_list, scene_manager_get_scene_state(nfc->scene_manager, NfcSceneDebug));

    view_dispatcher_switch_to_view(nfc->view_dispatcher, NfcViewVariableItemList);
}

bool nfc_scene_debug_on_event(void* context, SceneManagerEvent event) {
    NfcApp* nfc = context;
    bool consumed = false;

    if(event.type == SceneManagerEventTypeCustom) {
        if(event.event == DebugMenuIndexField) {
            scene_manager_set_scene_state(nfc->scene_manager, NfcSceneDebug, DebugMenuIndexField);
            scene_manager_next_scene(nfc->scene_manager, NfcSceneField);
            consumed = true;
        }
    }
    return consumed;
}

void nfc_scene_debug_on_exit(void* context) {
    NfcApp* nfc = context;

    scene_manager_set_scene_state(
        nfc->scene_manager,
        NfcSceneDebug,
        variable_item_list_get_selected_item_index(nfc->variable_item_list));
    variable_item_list_reset(nfc->variable_item_list);
}
