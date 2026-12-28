#include "../vgm_bench_i.h"
#include "vgm_bench_scope.h"

const uint16_t bench_scope_ranges[BENCH_SCOPE_RANGES] = {4095, 2048, 1024};
static const char* const range_names[BENCH_SCOPE_RANGES] = {"0-3.3 V", "0-1.65 V", "0-0.8 V"};
static const char* const input_names[] = {"GPIO 26", "GPIO 27", "GPIO 28", "GPIO 29"};
static const char* const second_names[] = {"None", "GPIO 26", "GPIO 27", "GPIO 28", "GPIO 29"};
static const char* const trigger_names[] = {"Off", "Rising", "Falling"};

static void input_changed(VariableItem* item) {
    VgmBench* app = variable_item_get_context(item);
    app->scope.input = variable_item_get_current_value_index(item);
    variable_item_set_current_value_text(item, input_names[app->scope.input]);
}

static void second_changed(VariableItem* item) {
    VgmBench* app = variable_item_get_context(item);
    app->scope.second = variable_item_get_current_value_index(item);
    variable_item_set_current_value_text(item, second_names[app->scope.second]);
}

static void trigger_changed(VariableItem* item) {
    VgmBench* app = variable_item_get_context(item);
    app->scope.trigger = variable_item_get_current_value_index(item);
    variable_item_set_current_value_text(item, trigger_names[app->scope.trigger]);
}

static void range_changed(VariableItem* item) {
    VgmBench* app = variable_item_get_context(item);
    app->scope.range = variable_item_get_current_value_index(item);
    variable_item_set_current_value_text(item, range_names[app->scope.range]);
}

void vgm_bench_scene_scope_setup_on_enter(void* context) {
    VgmBench* app = context;
    const BenchScopeSetup* scope = &app->scope;
    vgm_bench_add_choice(app, "Input", input_names, 4, input_changed, scope->input);
    vgm_bench_add_choice(app, "Second, dotted", second_names, 5, second_changed, scope->second);
    vgm_bench_add_choice(app, "Trigger", trigger_names, 3, trigger_changed, scope->trigger);
    vgm_bench_add_choice(
        app, "Range", range_names, BENCH_SCOPE_RANGES, range_changed, scope->range);
    variable_item_list_set_enter_callback(app->list, NULL, app);
    variable_item_list_set_selected_item(app->list, 0);
    view_dispatcher_switch_to_view(app->view_dispatcher, VgmBenchViewList);
}

bool vgm_bench_scene_scope_setup_on_event(void* context, SceneManagerEvent event) {
    UNUSED(context);
    UNUSED(event);
    return false;
}

void vgm_bench_scene_scope_setup_on_exit(void* context) {
    VgmBench* app = context;
    variable_item_list_reset(app->list);
}
