#include "../vgm_bench_i.h"

typedef enum {
    GenMenuPwm,
    GenMenuUart,
    GenMenuI2c,
    GenMenuSpi,
    GenMenuReplay,
    GenMenuStop,
} GenMenu;

void vgm_bench_scene_gen_menu_on_enter(void* context) {
    VgmBench* app = context;
    Submenu* submenu = app->submenu;
    submenu_set_header(submenu, app->generating ? "Generator: on" : "Generator");
    submenu_add_item(submenu, "Clock, PWM", GenMenuPwm, vgm_bench_submenu_chosen, app);
    submenu_add_item(submenu, "UART Message", GenMenuUart, vgm_bench_submenu_chosen, app);
    submenu_add_item(submenu, "I2C Message", GenMenuI2c, vgm_bench_submenu_chosen, app);
    submenu_add_item(submenu, "SPI Message", GenMenuSpi, vgm_bench_submenu_chosen, app);
    submenu_add_item(submenu, "Replay Capture", GenMenuReplay, vgm_bench_submenu_chosen, app);
    submenu_add_item(submenu, "Stop Output", GenMenuStop, vgm_bench_submenu_chosen, app);
    submenu_set_selected_item(
        submenu, scene_manager_get_scene_state(app->scene_manager, VgmBenchSceneGenMenu));
    view_dispatcher_switch_to_view(app->view_dispatcher, VgmBenchViewSubmenu);
}

static void replay(VgmBench* app) {
    if(!app->capture.samples) {
        vgm_bench_show(
            app, "Nothing to replay", "Capture something with the\nlogic analyzer first.");
        return;
    }
    bench_client_begin(app->client, BenchLinkGenReplay);
    bench_client_put(app->client, app->capture.channels, 2);
    bench_client_put(app->client, BENCH_LINK_LOOP, 1);
    const BenchLinkStatus status = bench_client_send(app->client);
    if(status == BenchLinkOk) {
        app->generating = true;
        vgm_bench_show(
            app,
            "Replaying",
            "The same pins drive now what\nthey captured, over and over.\nDisconnect other outputs!");
    } else if(status == BenchLinkBadState) {
        vgm_bench_show(
            app, "Nothing to replay", "The module forgot the capture.\nPlease make it again.");
    } else {
        vgm_bench_show(app, "No output", bench_client_error(status));
    }
}

bool vgm_bench_scene_gen_menu_on_event(void* context, SceneManagerEvent event) {
    VgmBench* app = context;
    if(event.type != SceneManagerEventTypeCustom) return false;
    scene_manager_set_scene_state(app->scene_manager, VgmBenchSceneGenMenu, event.event);
    switch(event.event) {
    case GenMenuPwm:
        scene_manager_next_scene(app->scene_manager, VgmBenchSceneGenPwm);
        break;
    case GenMenuReplay:
        if(vgm_bench_is_ready(app)) replay(app);
        break;
    case GenMenuStop:
        if(!vgm_bench_is_ready(app)) break;
        bench_client_begin(app->client, BenchLinkGenStop);
        if(bench_client_send(app->client) == BenchLinkOk) {
            app->generating = false;
            vgm_bench_show(app, "Stopped", "No pin is driven now.");
        } else {
            vgm_bench_show(app, "Not stopped", bench_client_error(BenchLinkLost));
        }
        break;
    default:
        app->message = event.event - GenMenuUart;
        scene_manager_next_scene(app->scene_manager, VgmBenchSceneGenMessage);
        break;
    }
    return true;
}

void vgm_bench_scene_gen_menu_on_exit(void* context) {
    VgmBench* app = context;
    submenu_reset(app->submenu);
}
