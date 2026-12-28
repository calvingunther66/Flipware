#include "../vgm_bench_i.h"

typedef enum {
    MenuLogic,
    MenuScope,
    MenuGenerator,
    MenuBigScreen,
    MenuPins,
} Menu;

void vgm_bench_scene_menu_on_enter(void* context) {
    VgmBench* app = context;
    Submenu* submenu = app->submenu;
    submenu_set_header(submenu, "VGM Bench");
    submenu_add_item(submenu, "Logic Analyzer", MenuLogic, vgm_bench_submenu_chosen, app);
    submenu_add_item(submenu, "Oscilloscope", MenuScope, vgm_bench_submenu_chosen, app);
    submenu_add_item(submenu, "Signal Generator", MenuGenerator, vgm_bench_submenu_chosen, app);
    submenu_add_item(submenu, "Big Screen", MenuBigScreen, vgm_bench_submenu_chosen, app);
    submenu_add_item(submenu, "Pins", MenuPins, vgm_bench_submenu_chosen, app);
    submenu_set_selected_item(
        submenu, scene_manager_get_scene_state(app->scene_manager, VgmBenchSceneMenu));
    view_dispatcher_switch_to_view(app->view_dispatcher, VgmBenchViewSubmenu);
}

bool vgm_bench_scene_menu_on_event(void* context, SceneManagerEvent event) {
    VgmBench* app = context;
    if(event.type == SceneManagerEventTypeBack) {
        // Not to the warning again
        scene_manager_stop(app->scene_manager);
        view_dispatcher_stop(app->view_dispatcher);
        return true;
    }
    if(event.type != SceneManagerEventTypeCustom) return false;
    scene_manager_set_scene_state(app->scene_manager, VgmBenchSceneMenu, event.event);
    BenchLinkStatus status;
    switch(event.event) {
    case MenuLogic:
        scene_manager_next_scene(app->scene_manager, VgmBenchSceneLogicSetup);
        break;
    case MenuScope:
        if(vgm_bench_is_ready(app)) {
            scene_manager_next_scene(app->scene_manager, VgmBenchSceneScope);
        }
        break;
    case MenuGenerator:
        scene_manager_next_scene(app->scene_manager, VgmBenchSceneGenMenu);
        break;
    case MenuBigScreen:
        if(!vgm_bench_is_ready(app)) break;
        bench_client_begin(app->client, BenchLinkScreen);
        bench_client_put(app->client, true, 1);
        status = bench_client_send(app->client);
        if(status == BenchLinkOk) {
            scene_manager_next_scene(app->scene_manager, VgmBenchSceneBigScreen);
        } else {
            vgm_bench_show(app, "No picture", bench_client_error(status));
        }
        break;
    default:
        vgm_bench_show(
            app,
            "Module pins, 3.3 V",
            "GPIO 16, 17, 21-29\n"
            "Analog: 26-29\n"
            "The LED is on 21, 24 and 25");
        break;
    }
    return true;
}

void vgm_bench_scene_menu_on_exit(void* context) {
    VgmBench* app = context;
    submenu_reset(app->submenu);
}
