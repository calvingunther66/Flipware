#include "../ibutton_i.h"

enum SubmenuIndex {
    SubmenuIndexEraseTm01x,
};

static void ibutton_scene_extra_actions_submenu_callback(void* context, uint32_t index) {
    iButton* ibutton = context;
    view_dispatcher_send_custom_event(ibutton->view_dispatcher, index);
}

void ibutton_scene_extra_actions_on_enter(void* context) {
    iButton* ibutton = context;
    Submenu* submenu = ibutton->submenu;

    submenu_add_item(
        submenu,
        "Erase TM01x",
        SubmenuIndexEraseTm01x,
        ibutton_scene_extra_actions_submenu_callback,
        ibutton);

    submenu_set_selected_item(
        submenu, scene_manager_get_scene_state(ibutton->scene_manager, iButtonSceneExtraActions));

    view_dispatcher_switch_to_view(ibutton->view_dispatcher, iButtonViewSubmenu);
}

bool ibutton_scene_extra_actions_on_event(void* context, SceneManagerEvent event) {
    iButton* ibutton = context;
    bool consumed = false;

    if(event.type == SceneManagerEventTypeCustom) {
        scene_manager_set_scene_state(
            ibutton->scene_manager, iButtonSceneExtraActions, event.event);
        consumed = true;

        if(event.event == SubmenuIndexEraseTm01x) {
            scene_manager_next_scene(ibutton->scene_manager, iButtonSceneExtraActionsEraseTm01x);
        }
    } else if(event.type == SceneManagerEventTypeBack) {
        scene_manager_set_scene_state(ibutton->scene_manager, iButtonSceneExtraActions, 0);
    }

    return consumed;
}

void ibutton_scene_extra_actions_on_exit(void* context) {
    iButton* ibutton = context;
    submenu_reset(ibutton->submenu);
}
