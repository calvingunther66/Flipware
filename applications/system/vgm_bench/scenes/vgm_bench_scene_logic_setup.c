#include "../vgm_bench_i.h"
#include "vgm_bench_logic.h"

typedef enum {
    ItemCapture,
    ItemPins,
    ItemRate,
    ItemLength,
    ItemTrigger,
    ItemTriggerPin,
    ItemBefore,
    ItemShow,
} Item;

const BenchPins bench_logic_pins[BENCH_LOGIC_PINS] = {
    {"16", 0x001},
    {"16, 17", 0x003},
    {"16-23", 0x00F},
    {"26-29", 0x0F0},
    {"16-29", 0x0FF},
    {"All 11", 0x7FF},
};
// The last four divide the module's clock evenly.
const uint32_t bench_logic_rates[BENCH_LOGIC_RATES] = {
    1000,
    2000,
    5000,
    10000,
    20000,
    50000,
    100000,
    200000,
    500000,
    1000000,
    2000000,
    5000000,
    10000000,
    21000000,
    31500000,
    63000000,
    126000000,
};
const uint32_t bench_logic_lengths[BENCH_LOGIC_LENGTHS] =
    {1000, 5000, 20000, 50000, 200000, 500000, 2000000, 10000000};
const uint8_t bench_logic_before[BENCH_LOGIC_BEFORE] = {0, 10, 50, 90};

static const char* const length_names[BENCH_LOGIC_LENGTHS] =
    {"1k", "5k", "20k", "50k", "200k", "500k", "2M", "10M"};
static const char* const trigger_names[BenchTriggerCount] =
    {"None", "Rising", "Falling", "Any edge", "High", "Low"};
static const char* const before_names[BENCH_LOGIC_BEFORE] = {"0 %", "10 %", "50 %", "90 %"};

static VariableItem* capture_item;

static void show_time(VgmBench* app) {
    char text[24];
    bench_format_time(
        text,
        sizeof(text),
        bench_logic_lengths[app->logic.length],
        bench_logic_rates[app->logic.rate]);
    variable_item_set_current_value_text(capture_item, text);
}

static void show_rate(VariableItem* item, uint8_t index) {
    char text[24];
    bench_format_rate(text, sizeof(text), bench_logic_rates[index]);
    variable_item_set_current_value_text(item, text);
}

static void pins_changed(VariableItem* item) {
    VgmBench* app = variable_item_get_context(item);
    app->logic.pins = variable_item_get_current_value_index(item);
    variable_item_set_current_value_text(item, bench_logic_pins[app->logic.pins].name);
}

static void rate_changed(VariableItem* item) {
    VgmBench* app = variable_item_get_context(item);
    app->logic.rate = variable_item_get_current_value_index(item);
    show_rate(item, app->logic.rate);
    show_time(app);
}

static void length_changed(VariableItem* item) {
    VgmBench* app = variable_item_get_context(item);
    app->logic.length = variable_item_get_current_value_index(item);
    variable_item_set_current_value_text(item, length_names[app->logic.length]);
    show_time(app);
}

static void trigger_changed(VariableItem* item) {
    VgmBench* app = variable_item_get_context(item);
    app->logic.trigger = variable_item_get_current_value_index(item);
    variable_item_set_current_value_text(item, trigger_names[app->logic.trigger]);
}

static void trigger_pin_changed(VariableItem* item) {
    VgmBench* app = variable_item_get_context(item);
    app->logic.trigger_channel = variable_item_get_current_value_index(item);
    vgm_bench_show_pin(item, app->logic.trigger_channel);
}

static void before_changed(VariableItem* item) {
    VgmBench* app = variable_item_get_context(item);
    app->logic.before = variable_item_get_current_value_index(item);
    variable_item_set_current_value_text(item, before_names[app->logic.before]);
}

void vgm_bench_scene_logic_setup_on_enter(void* context) {
    VgmBench* app = context;
    VariableItemList* list = app->list;
    const BenchLogicSetup* logic = &app->logic;
    capture_item = variable_item_list_add(list, "Capture", 1, NULL, app);
    show_time(app);
    VariableItem* item = variable_item_list_add(list, "Pins", BENCH_LOGIC_PINS, pins_changed, app);
    variable_item_set_current_value_index(item, logic->pins);
    variable_item_set_current_value_text(item, bench_logic_pins[logic->pins].name);
    item = variable_item_list_add(list, "Speed", BENCH_LOGIC_RATES, rate_changed, app);
    variable_item_set_current_value_index(item, logic->rate);
    show_rate(item, logic->rate);
    vgm_bench_add_choice(
        app, "Samples", length_names, BENCH_LOGIC_LENGTHS, length_changed, logic->length);
    vgm_bench_add_choice(
        app, "Trigger", trigger_names, BenchTriggerCount, trigger_changed, logic->trigger);
    vgm_bench_add_pin(app, "Trigger pin", trigger_pin_changed, logic->trigger_channel, false);
    vgm_bench_add_choice(
        app, "Before it", before_names, BENCH_LOGIC_BEFORE, before_changed, logic->before);
    if(app->capture.samples) variable_item_list_add(list, "Show last capture", 1, NULL, app);
    variable_item_list_set_enter_callback(list, vgm_bench_list_entered, app);
    variable_item_list_set_selected_item(
        list, scene_manager_get_scene_state(app->scene_manager, VgmBenchSceneLogicSetup));
    view_dispatcher_switch_to_view(app->view_dispatcher, VgmBenchViewList);
}

bool vgm_bench_scene_logic_setup_on_event(void* context, SceneManagerEvent event) {
    VgmBench* app = context;
    if(event.type != SceneManagerEventTypeCustom) return false;
    if(event.event == ItemCapture) {
        if(vgm_bench_is_ready(app)) {
            scene_manager_next_scene(app->scene_manager, VgmBenchSceneLogicRun);
        }
    } else if(event.event == ItemShow) {
        scene_manager_next_scene(app->scene_manager, VgmBenchSceneWave);
    }
    return true;
}

void vgm_bench_scene_logic_setup_on_exit(void* context) {
    VgmBench* app = context;
    scene_manager_set_scene_state(
        app->scene_manager,
        VgmBenchSceneLogicSetup,
        variable_item_list_get_selected_item_index(app->list));
    variable_item_list_reset(app->list);
}
