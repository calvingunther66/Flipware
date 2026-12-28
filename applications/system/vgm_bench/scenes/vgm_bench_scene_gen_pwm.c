#include "../vgm_bench_i.h"

typedef enum {
    ItemStart,
    ItemPin,
    ItemFrequency,
    ItemDuty,
} Item;

// Without the last two, whose PWM hardware makes the picture on HDMI
#define PINS (BENCH_CHANNELS - 2)

// Left and Right go through these, OK takes any number.
static const uint32_t frequencies[] = {
    50,
    100,
    440,
    1000,
    5000,
    10000,
    38000,
    50000,
    100000,
    500000,
    1000000,
    2000000,
    5000000,
    10000000,
};

static uint8_t nearest(uint32_t frequency) {
    uint8_t index = 0;
    while(index + 1u < COUNT_OF(frequencies) && frequencies[index + 1] <= frequency)
        index++;
    return index;
}

static void show_frequency(VariableItem* item, uint32_t frequency) {
    char text[24];
    bench_format_rate(text, sizeof(text), frequency);
    variable_item_set_current_value_text(item, text);
}

static void show_duty(VariableItem* item, uint8_t duty) {
    char text[8];
    snprintf(text, sizeof(text), "%u %%", duty);
    variable_item_set_current_value_text(item, text);
}

static void pin_changed(VariableItem* item) {
    VgmBench* app = variable_item_get_context(item);
    app->pwm.channel = variable_item_get_current_value_index(item);
    vgm_bench_show_pin(item, app->pwm.channel);
}

static void frequency_changed(VariableItem* item) {
    VgmBench* app = variable_item_get_context(item);
    app->pwm.frequency = frequencies[variable_item_get_current_value_index(item)];
    show_frequency(item, app->pwm.frequency);
}

static void duty_changed(VariableItem* item) {
    VgmBench* app = variable_item_get_context(item);
    app->pwm.duty = variable_item_get_current_value_index(item) * 5;
    show_duty(item, app->pwm.duty);
}

void vgm_bench_scene_gen_pwm_on_enter(void* context) {
    VgmBench* app = context;
    VariableItemList* list = app->list;
    variable_item_list_add(list, "Start", 1, NULL, app);
    VariableItem* item = variable_item_list_add(list, "Pin", PINS, pin_changed, app);
    variable_item_set_current_value_index(item, app->pwm.channel);
    vgm_bench_show_pin(item, app->pwm.channel);
    item =
        variable_item_list_add(list, "Frequency", COUNT_OF(frequencies), frequency_changed, app);
    variable_item_set_current_value_index(item, nearest(app->pwm.frequency));
    show_frequency(item, app->pwm.frequency);
    item = variable_item_list_add(list, "High for", 21, duty_changed, app);
    variable_item_set_current_value_index(item, app->pwm.duty / 5);
    show_duty(item, app->pwm.duty);
    variable_item_list_set_enter_callback(list, vgm_bench_list_entered, app);
    variable_item_list_set_selected_item(
        list, scene_manager_get_scene_state(app->scene_manager, VgmBenchSceneGenPwm));
    view_dispatcher_switch_to_view(app->view_dispatcher, VgmBenchViewList);
}

static void start(VgmBench* app) {
    bench_client_begin(app->client, BenchLinkGenPwm);
    bench_client_put(app->client, app->pwm.channel, 1);
    bench_client_put(app->client, app->pwm.frequency, 4);
    bench_client_put(app->client, app->pwm.duty * 10, 2);
    const BenchLinkStatus status = bench_client_send(app->client);
    if(status != BenchLinkOk) {
        vgm_bench_show(app, "No output", bench_client_error(status));
        return;
    }
    app->generating = true;
    char rate[24], text[80];
    bench_format_rate(rate, sizeof(rate), bench_client_get(app->client, 4));
    snprintf(
        text,
        sizeof(text),
        "%s on GPIO %s\nuntil you stop it or\nleave the app.",
        rate,
        bench_pin_names[app->pwm.channel]);
    vgm_bench_show(app, "Running", text);
}

bool vgm_bench_scene_gen_pwm_on_event(void* context, SceneManagerEvent event) {
    VgmBench* app = context;
    if(event.type != SceneManagerEventTypeCustom) return false;
    if(event.event == ItemStart) {
        if(vgm_bench_is_ready(app)) start(app);
    } else if(event.event == ItemFrequency) {
        scene_manager_set_scene_state(app->scene_manager, VgmBenchSceneGenInput, true);
        scene_manager_next_scene(app->scene_manager, VgmBenchSceneGenInput);
    }
    return true;
}

void vgm_bench_scene_gen_pwm_on_exit(void* context) {
    VgmBench* app = context;
    scene_manager_set_scene_state(
        app->scene_manager,
        VgmBenchSceneGenPwm,
        variable_item_list_get_selected_item_index(app->list));
    variable_item_list_reset(app->list);
}
