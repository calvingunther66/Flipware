#include "../nfc_app_i.h"

static void nfc_scene_settings_mfc_prng_changed(VariableItem* item) {
    NfcApp* nfc = variable_item_get_context(item);
    uint8_t index = variable_item_get_current_value_index(item);

    if(index < MfClassicListenerPrngModeNum) {
        nfc->settings->mfc_prng_mode = (MfClassicListenerPrngMode)index;
        variable_item_set_current_value_text(
            item, nfc_settings_get_mfc_prng_mode_name(nfc->settings->mfc_prng_mode));
        nfc_settings_save(nfc->settings);
    }
}

void nfc_scene_settings_on_enter(void* context) {
    NfcApp* nfc = context;
    VariableItemList* variable_item_list = nfc->variable_item_list;

    variable_item_list_reset(variable_item_list);

    VariableItem* item = variable_item_list_add(
        variable_item_list,
        "MFC PRNG",
        MfClassicListenerPrngModeNum,
        nfc_scene_settings_mfc_prng_changed,
        nfc);

    variable_item_set_current_value_index(item, nfc->settings->mfc_prng_mode);
    variable_item_set_current_value_text(
        item, nfc_settings_get_mfc_prng_mode_name(nfc->settings->mfc_prng_mode));

    variable_item_list_set_selected_item(
        variable_item_list, scene_manager_get_scene_state(nfc->scene_manager, NfcSceneSettings));

    view_dispatcher_switch_to_view(nfc->view_dispatcher, NfcViewVariableItemList);
}

bool nfc_scene_settings_on_event(void* context, SceneManagerEvent event) {
    UNUSED(context);
    UNUSED(event);
    return false;
}

void nfc_scene_settings_on_exit(void* context) {
    NfcApp* nfc = context;
    scene_manager_set_scene_state(
        nfc->scene_manager,
        NfcSceneSettings,
        variable_item_list_get_selected_item_index(nfc->variable_item_list));
    variable_item_list_reset(nfc->variable_item_list);
}
