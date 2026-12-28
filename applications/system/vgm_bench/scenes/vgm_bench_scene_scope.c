#include "../vgm_bench_i.h"
#include "vgm_bench_scope.h"

#define POINTS_PER_DIVISION 16
// Below this the module samples more often than there are points.
#define RATE_MIN            800
// The ADC does 500,000 in a second, for all inputs together.
#define RATE_MAX            500000
#define LEVEL_STEP          82 // of 4095: 66 mV

const uint32_t bench_scope_divisions[BENCH_SCOPE_DIVISIONS] =
    {50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000, 50000, 100000, 200000};

static uint16_t stride;
static uint8_t failures;

static void start(VgmBench* app) {
    const BenchScopeSetup* setup = &app->scope;
    ScopeViewState* state = &app->scope_state;
    const uint8_t second = setup->second && setup->second - 1 != setup->input ? setup->second : 0;
    state->input_count = second ? 2 : 1;
    uint32_t rate;
    while(true) {
        state->division_us = bench_scope_divisions[app->scope.division];
        rate = 1000000ull * POINTS_PER_DIVISION / state->division_us;
        if(rate * state->input_count <= RATE_MAX) break;
        app->scope.division++; // two inputs at the shortest time are too fast
    }
    stride = 1;
    while(rate * stride < RATE_MIN)
        stride++;
    state->have = false;
    state->full = bench_scope_ranges[setup->range];
    state->use_trigger = setup->trigger != 0;
    bench_client_begin(app->client, BenchLinkScopeStart);
    bench_client_put(app->client, (1u << setup->input) | (second ? 1u << (second - 1) : 0), 1);
    bench_client_put(app->client, rate * stride, 4);
    const BenchLinkStatus status = bench_client_send(app->client);
    state->problem = status == BenchLinkOk ? NULL : bench_client_error(status);
    failures = 0;
}

static void show(VgmBench* app) {
    app->scope_state.level = app->scope.level;
    app->scope_state.hold = app->scope.hold;
    scope_view_set(app->scope_view, &app->scope_state);
}

static void read(VgmBench* app) {
    const BenchScopeSetup* setup = &app->scope;
    ScopeViewState* state = &app->scope_state;
    bench_client_begin(app->client, BenchLinkScopeRead);
    bench_client_put(app->client, setup->trigger ? setup->input : 0xFF, 1);
    bench_client_put(app->client, setup->trigger == 2, 1);
    bench_client_put(app->client, setup->level, 2);
    bench_client_put(app->client, SCOPE_POINTS, 2);
    bench_client_put(app->client, SCOPE_POINTS / 4, 2);
    bench_client_put(app->client, stride, 2);
    const BenchLinkStatus status = bench_client_send(app->client);
    if(status != BenchLinkOk) {
        // One may get lost, and PulseView may have taken over.
        if(++failures == 5) state->problem = "The scope was stopped.\nPress OK to go on.";
        return;
    }
    failures = 0;
    const uint8_t flags = bench_client_get(app->client, 1);
    if(!(flags & 1)) return;
    // Values take turns in the order of the inputs; ours may be the other way.
    const bool swapped = state->input_count == 2 && setup->second - 1 < setup->input;
    for(uint8_t i = 0; i < SCOPE_POINTS; i++) {
        for(uint8_t input = 0; input < state->input_count; input++) {
            state->values[input ^ swapped][i] = bench_client_get(app->client, 2);
        }
    }
    state->have = true;
    state->triggered = flags & 2;
}

static void view_event(void* context, ScopeViewEvent event) {
    vgm_bench_list_entered(context, event);
}

void vgm_bench_scene_scope_on_enter(void* context) {
    VgmBench* app = context;
    app->scope.hold = false;
    start(app);
    show(app);
    scope_view_set_callback(app->scope_view, view_event, app);
    view_dispatcher_switch_to_view(app->view_dispatcher, VgmBenchViewScope);
}

bool vgm_bench_scene_scope_on_event(void* context, SceneManagerEvent event) {
    VgmBench* app = context;
    BenchScopeSetup* setup = &app->scope;
    if(event.type == SceneManagerEventTypeTick) {
        if(setup->hold || app->scope_state.problem) return true;
        read(app);
        show(app);
        return true;
    }
    if(event.type != SceneManagerEventTypeCustom) return false;
    switch(event.event) {
    case ScopeViewSlower:
        if(setup->division + 1 < BENCH_SCOPE_DIVISIONS) {
            setup->division++;
            setup->hold = false;
            start(app);
        }
        break;
    case ScopeViewFaster:
        if(setup->division) {
            setup->division--;
            setup->hold = false;
            start(app);
        }
        break;
    case ScopeViewLevelUp:
        setup->level = MIN(setup->level + LEVEL_STEP, 4095);
        break;
    case ScopeViewLevelDown:
        setup->level = MAX(setup->level - LEVEL_STEP, 0);
        break;
    case ScopeViewHold:
        if(app->scope_state.problem) {
            start(app);
        } else {
            setup->hold = !setup->hold;
        }
        break;
    default:
        scene_manager_next_scene(app->scene_manager, VgmBenchSceneScopeSetup);
        return true;
    }
    show(app);
    return true;
}

void vgm_bench_scene_scope_on_exit(void* context) {
    VgmBench* app = context;
    bench_client_begin(app->client, BenchLinkScopeStop);
    bench_client_send(app->client);
}
