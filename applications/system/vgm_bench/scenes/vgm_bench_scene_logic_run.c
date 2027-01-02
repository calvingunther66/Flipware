#include "../vgm_bench_i.h"
#include "vgm_bench_logic.h"

// Left for the rest of the app: decoders, their notes and the lists
#define HEAP_RESERVE (24u * 1024u)

typedef enum {
    RunEventStop, // or the OK of a failure
} RunEvent;

static BenchState shown;

static void pressed(DialogExResult result, void* context) {
    VgmBench* app = context;
    if(result == DialogExResultCenter) {
        view_dispatcher_send_custom_event(app->view_dispatcher, RunEventStop);
    }
}

static BenchLinkStatus start(VgmBench* app) {
    const BenchLogicSetup* logic = &app->logic;
    const uint32_t samples = bench_logic_lengths[logic->length];
    const uint16_t pin = 1u << logic->trigger_channel;
    const bool waits = logic->trigger != BenchTriggerNone;
    uint16_t channels = bench_logic_pins[logic->pins].channels;
    if(waits) channels |= pin; // no surprises
    BenchClient* client = app->client;
    bench_client_begin(client, BenchLinkLogicStart);
    bench_client_put(client, channels, 2);
    bench_client_put(client, bench_logic_rates[logic->rate], 4);
    bench_client_put(client, samples, 4);
    bench_client_put(client, waits ? samples / 100 * bench_logic_before[logic->before] : 0, 4);
    const bool level = logic->trigger == BenchTriggerHigh || logic->trigger == BenchTriggerLow;
    bench_client_put(client, level ? pin : 0, 2);
    bench_client_put(client, logic->trigger == BenchTriggerHigh ? pin : 0, 2);
    bench_client_put(client, logic->trigger == BenchTriggerRising ? pin : 0, 2);
    bench_client_put(client, logic->trigger == BenchTriggerFalling ? pin : 0, 2);
    bench_client_put(client, logic->trigger == BenchTriggerEdge ? pin : 0, 2);
    const BenchLinkStatus status = bench_client_send(client);
    if(status == BenchLinkOk) {
        app->capture.channels = channels;
        app->capture.rate = bench_client_get(client, 4);
    }
    return status;
}

// Fetches the capture. What doesn't fit in the Flipper's memory stays behind.
static BenchLinkStatus fetch(VgmBench* app) {
    BenchClient* client = app->client;
    for(uint16_t part = 0;; part++) {
        bench_client_begin(client, BenchLinkLogicRead);
        bench_client_put(client, part, 2);
        const BenchLinkStatus status = bench_client_send(client);
        if(status != BenchLinkOk) return status;
        bench_client_get(client, 2);
        const bool more = bench_client_get(client, 1);
        size_t size;
        const uint8_t* runs = bench_client_rest(client, &size);
        if(size) {
            if(memmgr_heap_get_max_free_block() < size + HEAP_RESERVE ||
               !bench_capture_append(&app->capture, runs, size)) {
                app->capture_cut = true;
                return BenchLinkOk;
            }
        }
        if(!more) return BenchLinkOk;
    }
}

static void show_state(VgmBench* app, BenchState state) {
    shown = state;
    dialog_ex_set_header(
        app->dialog,
        state == BenchStateArmed ? "Waiting for trigger" :
        state == BenchStateDone  ? "Reading" :
                                   "Capturing",
        64,
        12,
        AlignCenter,
        AlignTop);
}

static void fail(VgmBench* app, const char* why) {
    vgm_bench_forget(app);
    shown = BenchStateFailed;
    dialog_ex_set_header(app->dialog, "No capture", 64, 2, AlignCenter, AlignTop);
    dialog_ex_set_text(app->dialog, why, 64, 31, AlignCenter, AlignCenter);
    dialog_ex_set_center_button_text(app->dialog, "OK");
}

void vgm_bench_scene_logic_run_on_enter(void* context) {
    VgmBench* app = context;
    DialogEx* dialog = app->dialog;
    vgm_bench_forget(app);
    show_state(app, BenchStateRunning);
    dialog_ex_set_center_button_text(dialog, "Stop");
    dialog_ex_set_context(dialog, app);
    dialog_ex_set_result_callback(dialog, pressed);
    view_dispatcher_switch_to_view(app->view_dispatcher, VgmBenchViewDialog);
    const BenchLinkStatus status = start(app);
    if(status != BenchLinkOk) fail(app, bench_client_error(status));
}

static void poll(VgmBench* app) {
    if(shown == BenchStateFailed) return;
    BenchClient* client = app->client;
    bench_client_begin(client, BenchLinkLogicStatus);
    BenchLinkStatus status = bench_client_send(client);
    if(status != BenchLinkOk) {
        fail(app, bench_client_error(status));
        return;
    }
    const BenchState state = bench_client_get(client, 1);
    bench_client_get(client, 1); // the error
    const bool cut = bench_client_get(client, 1);
    const uint32_t rate = bench_client_get(client, 4);
    bench_client_get(client, 8);
    const uint64_t trigger = bench_client_get(client, 8);
    if(state == BenchStateIdle) {
        fail(app, "Another app or PulseView\nstopped it.");
    } else if(state == BenchStateFailed) {
        fail(app, "The signals change too\nfast for this speed\nand these pins.");
    } else if(state == BenchStateDone) {
        show_state(app, state);
        status = fetch(app);
        if(status != BenchLinkOk) {
            fail(app, bench_client_error(status));
        } else if(!app->capture.samples) {
            fail(app, "Stopped before the\nfirst sample.");
        } else {
            app->capture_cut = app->capture_cut || cut;
            app->capture.rate = rate;
            app->capture.trigger = MIN(trigger, app->capture.samples - 1);
            wave_view_set_capture(app->wave_view, &app->capture, &app->decoded);
            scene_manager_next_scene(app->scene_manager, VgmBenchSceneWave);
        }
    } else if(state != shown) {
        show_state(app, state);
    }
}

bool vgm_bench_scene_logic_run_on_event(void* context, SceneManagerEvent event) {
    VgmBench* app = context;
    if(event.type == SceneManagerEventTypeTick) {
        poll(app);
        return true;
    }
    if(event.type == SceneManagerEventTypeCustom && event.event == RunEventStop) {
        if(shown == BenchStateFailed) return scene_manager_previous_scene(app->scene_manager);
        // Shows what there is.
        bench_client_begin(app->client, BenchLinkLogicStop);
        bench_client_send(app->client);
        return true;
    }
    if(event.type == SceneManagerEventTypeBack) {
        bench_client_begin(app->client, BenchLinkLogicFree);
        bench_client_send(app->client);
        vgm_bench_forget(app);
    }
    return false;
}

void vgm_bench_scene_logic_run_on_exit(void* context) {
    VgmBench* app = context;
    dialog_ex_reset(app->dialog);
}
