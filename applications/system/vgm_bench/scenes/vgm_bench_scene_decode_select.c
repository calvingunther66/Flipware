#include "../vgm_bench_i.h"

void vgm_bench_scene_decode_select_on_enter(void* context) {
    VgmBench* app = context;
    Submenu* submenu = app->submenu;
    if(!app->decoders) app->decoders = bench_decoders_alloc();
    const uint8_t count = bench_decoders_count(app->decoders);
    submenu_set_header(submenu, count ? "Decode" : "No decoders on the SD card");
    for(uint8_t i = 0; i < count; i++) {
        submenu_add_item(
            submenu, bench_decoders_get(app->decoders, i)->name, i, vgm_bench_submenu_chosen, app);
    }
    if(count) submenu_set_selected_item(submenu, app->decoder);
    view_dispatcher_switch_to_view(app->view_dispatcher, VgmBenchViewSubmenu);
}

bool vgm_bench_scene_decode_select_on_event(void* context, SceneManagerEvent event) {
    VgmBench* app = context;
    if(event.type != SceneManagerEventTypeCustom) return false;
    app->decoder = event.event;
    scene_manager_next_scene(app->scene_manager, VgmBenchSceneDecodeSetup);
    return true;
}

void vgm_bench_scene_decode_select_on_exit(void* context) {
    VgmBench* app = context;
    submenu_reset(app->submenu);
}
