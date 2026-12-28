#include "../vgm_bench_i.h"

static void pressed(void* context) {
    vgm_bench_list_entered(context, 0);
}

void vgm_bench_scene_wave_on_enter(void* context) {
    VgmBench* app = context;
    wave_view_set_callback(app->wave_view, pressed, app);
    view_dispatcher_switch_to_view(app->view_dispatcher, VgmBenchViewWave);
}

bool vgm_bench_scene_wave_on_event(void* context, SceneManagerEvent event) {
    VgmBench* app = context;
    if(event.type == SceneManagerEventTypeCustom) {
        scene_manager_next_scene(app->scene_manager, VgmBenchSceneWaveMenu);
        return true;
    }
    if(event.type == SceneManagerEventTypeBack) {
        // Past the scene that captures, or it would do so again
        return scene_manager_search_and_switch_to_previous_scene(
            app->scene_manager, VgmBenchSceneLogicSetup);
    }
    return false;
}

void vgm_bench_scene_wave_on_exit(void* context) {
    UNUSED(context);
}
