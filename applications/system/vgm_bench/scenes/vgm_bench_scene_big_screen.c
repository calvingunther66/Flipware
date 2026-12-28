#include "../vgm_bench_i.h"

static void pressed(void* context, InputKey key, bool held) {
    static const uint8_t keys[] = {
        [InputKeyUp] = BenchScreenKeyUp,
        [InputKeyDown] = BenchScreenKeyDown,
        [InputKeyLeft] = BenchScreenKeyLeft,
        [InputKeyRight] = BenchScreenKeyRight,
        [InputKeyOk] = BenchScreenKeyTrigger,
    };
    vgm_bench_list_entered(context, held ? BenchScreenKeyHold : keys[key]);
}

static BenchLinkStatus show(VgmBench* app, bool on) {
    bench_client_begin(app->client, BenchLinkScreen);
    bench_client_put(app->client, on, 1);
    return bench_client_send(app->client);
}

void vgm_bench_scene_big_screen_on_enter(void* context) {
    VgmBench* app = context;
    remote_view_set_callback(app->remote_view, pressed, app);
    view_dispatcher_switch_to_view(app->view_dispatcher, VgmBenchViewRemote);
}

bool vgm_bench_scene_big_screen_on_event(void* context, SceneManagerEvent event) {
    VgmBench* app = context;
    if(event.type != SceneManagerEventTypeCustom) return false;
    bench_client_begin(app->client, BenchLinkScreenKey);
    bench_client_put(app->client, event.event, 1);
    if(bench_client_send(app->client) == BenchLinkBadState) {
        // It was closed there, or the module started again: once more.
        show(app, true);
    }
    return true;
}

void vgm_bench_scene_big_screen_on_exit(void* context) {
    VgmBench* app = context;
    show(app, false);
}
