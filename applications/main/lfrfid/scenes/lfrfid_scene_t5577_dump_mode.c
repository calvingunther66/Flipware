#include "../lfrfid_i.h"

typedef enum {
    T5577DumpModeNoPass,
    T5577DumpModeWithPass,
} T5577DumpModeIndex;

static void lfrfid_scene_t5577_dump_mode_submenu_callback(void* context, uint32_t index) {
    LfRfid* app = context;
    view_dispatcher_send_custom_event(app->view_dispatcher, index);
}

void lfrfid_scene_t5577_dump_mode_on_enter(void* context) {
    LfRfid* app = context;
    Submenu* submenu = app->submenu;

    submenu_set_header(submenu, app->t5577_dump_is_write ? "Write T5577 Dump" : "Read T5577 Dump");
    submenu_add_item(
        submenu,
        "Without Password",
        T5577DumpModeNoPass,
        lfrfid_scene_t5577_dump_mode_submenu_callback,
        app);
    submenu_add_item(
        submenu,
        "With Password",
        T5577DumpModeWithPass,
        lfrfid_scene_t5577_dump_mode_submenu_callback,
        app);

    view_dispatcher_switch_to_view(app->view_dispatcher, LfRfidViewSubmenu);
}

bool lfrfid_scene_t5577_dump_mode_on_event(void* context, SceneManagerEvent event) {
    LfRfid* app = context;
    bool consumed = false;

    if(event.type == SceneManagerEventTypeCustom) {
        LfRfidScene next_scene = app->t5577_dump_is_write ? LfRfidSceneT5577WriteConfirm :
                                                            LfRfidSceneT5577Read;

        if(event.event == T5577DumpModeNoPass) {
            app->t5577_dump.with_password = false;
            app->t5577_dump.password = 0;
            scene_manager_next_scene(app->scene_manager, next_scene);
            consumed = true;
        } else if(event.event == T5577DumpModeWithPass) {
            app->t5577_dump.with_password = true;
            scene_manager_set_scene_state(
                app->scene_manager, LfRfidSceneEnterPassword, next_scene);
            scene_manager_next_scene(app->scene_manager, LfRfidSceneEnterPassword);
            consumed = true;
        }
    } else if(event.type == SceneManagerEventTypeBack) {
        if(!scene_manager_search_and_switch_to_previous_scene(
               app->scene_manager, LfRfidSceneExtraActions)) {
            scene_manager_search_and_switch_to_previous_scene(
                app->scene_manager, LfRfidSceneT5577DumpView);
        }
        consumed = true;
    }

    return consumed;
}

void lfrfid_scene_t5577_dump_mode_on_exit(void* context) {
    LfRfid* app = context;
    submenu_reset(app->submenu);
}
