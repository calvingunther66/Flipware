#include "../vgm_bench_i.h"

static void chosen(void* context, uint16_t index) {
    vgm_bench_list_entered(context, index);
}

void vgm_bench_scene_decode_list_on_enter(void* context) {
    VgmBench* app = context;
    note_list_set_callback(app->note_list, chosen, app);
    view_dispatcher_switch_to_view(app->view_dispatcher, VgmBenchViewNotes);
}

bool vgm_bench_scene_decode_list_on_event(void* context, SceneManagerEvent event) {
    VgmBench* app = context;
    if(event.type == SceneManagerEventTypeCustom && event.event < app->decoded.count) {
        // About four of them on the screen
        const BenchNote* note = &app->decoded.notes[event.event];
        const uint32_t length = MAX(note->end - note->start, 8u);
        wave_view_go_to(app->wave_view, note->start + length / 2, MIN(length, UINT32_MAX / 4) * 4);
    } else if(event.type != SceneManagerEventTypeBack) {
        return false;
    }
    return scene_manager_search_and_switch_to_previous_scene(
        app->scene_manager, VgmBenchSceneWave);
}

void vgm_bench_scene_decode_list_on_exit(void* context) {
    UNUSED(context);
}
