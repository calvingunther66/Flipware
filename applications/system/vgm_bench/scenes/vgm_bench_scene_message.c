#include "../vgm_bench_i.h"

static void pressed(DialogExResult result, void* context) {
    VgmBench* app = context;
    if(result == DialogExResultCenter) {
        view_dispatcher_send_custom_event(app->view_dispatcher, 0);
    }
}

void vgm_bench_scene_message_on_enter(void* context) {
    VgmBench* app = context;
    DialogEx* dialog = app->dialog;
    dialog_ex_set_header(dialog, app->message_header, 64, 2, AlignCenter, AlignTop);
    dialog_ex_set_text(dialog, app->message_text, 64, 31, AlignCenter, AlignCenter);
    dialog_ex_set_center_button_text(dialog, "OK");
    dialog_ex_set_context(dialog, app);
    dialog_ex_set_result_callback(dialog, pressed);
    view_dispatcher_switch_to_view(app->view_dispatcher, VgmBenchViewDialog);
}

bool vgm_bench_scene_message_on_event(void* context, SceneManagerEvent event) {
    VgmBench* app = context;
    if(event.type != SceneManagerEventTypeCustom) return false;
    scene_manager_previous_scene(app->scene_manager);
    return true;
}

void vgm_bench_scene_message_on_exit(void* context) {
    VgmBench* app = context;
    dialog_ex_reset(app->dialog);
}
