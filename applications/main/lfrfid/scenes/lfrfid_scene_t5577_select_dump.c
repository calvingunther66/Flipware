#include "../lfrfid_i.h"

void lfrfid_scene_t5577_select_dump_on_enter(void* context) {
    LfRfid* app = context;

    if(lfrfid_load_t5577_dump_from_file_select(app)) {
        scene_manager_next_scene(app->scene_manager, LfRfidSceneT5577DumpMode);
    } else {
        scene_manager_previous_scene(app->scene_manager);
    }
}

bool lfrfid_scene_t5577_select_dump_on_event(void* context, SceneManagerEvent event) {
    UNUSED(context);
    UNUSED(event);
    return false;
}

void lfrfid_scene_t5577_select_dump_on_exit(void* context) {
    UNUSED(context);
}
