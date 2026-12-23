#include "../infrared_app_i.h"

#include "common/infrared_scene_universal_common.h"

static void infrared_scene_universal_submenu_callback(void* context, uint32_t index) {
    InfraredApp* infrared = context;
    view_dispatcher_send_custom_event(infrared->view_dispatcher, index);
}

void infrared_scene_universal_on_enter(void* context) {
    InfraredApp* infrared = context;
    Submenu* submenu = infrared->submenu;
    const size_t remote_count = infrared_scene_universal_remote_count();

    for(size_t i = 0; i < remote_count; i++) {
        submenu_add_item(
            submenu,
            infrared_scene_universal_remote_name(i),
            i,
            infrared_scene_universal_submenu_callback,
            context);
    }

    submenu_add_item(
        submenu,
        "Load from Library File",
        remote_count,
        infrared_scene_universal_submenu_callback,
        context);

    submenu_set_selected_item(
        submenu, scene_manager_get_scene_state(infrared->scene_manager, InfraredSceneUniversal));

    view_dispatcher_switch_to_view(infrared->view_dispatcher, InfraredViewSubmenu);
}

bool infrared_scene_universal_on_event(void* context, SceneManagerEvent event) {
    InfraredApp* infrared = context;
    SceneManager* scene_manager = infrared->scene_manager;
    bool consumed = false;

    if(event.type == SceneManagerEventTypeCustom) {
        const size_t remote_count = infrared_scene_universal_remote_count();
        if(event.event < remote_count) {
            scene_manager_set_scene_state(scene_manager, InfraredSceneUniversal, event.event);
            scene_manager_next_scene(scene_manager, InfraredSceneUniversalRemote);
            consumed = true;
        } else if(event.event == remote_count) {
            scene_manager_set_scene_state(scene_manager, InfraredSceneUniversal, event.event);
            scene_manager_next_scene(scene_manager, InfraredSceneUniversalFromFile);
            consumed = true;
        }
    }

    return consumed;
}

void infrared_scene_universal_on_exit(void* context) {
    InfraredApp* infrared = context;
    submenu_reset(infrared->submenu);
}
