#include "../vgm_bench_i.h"

// The items of the list, for the callbacks: they are only told which one.
static VariableItem* items[BENCH_DECODER_INPUTS_MAX + BENCH_DECODER_OPTIONS_MAX];

static uint8_t find_item(const VariableItem* item) {
    uint8_t index = 0;
    while(items[index] != item) {
        index++;
        furi_check(index < COUNT_OF(items));
    }
    return index;
}

static void input_changed(VariableItem* item) {
    VgmBench* app = variable_item_get_context(item);
    const uint8_t value = variable_item_get_current_value_index(item);
    const uint8_t channel = value < BENCH_CHANNELS ? value : BENCH_DECODER_NO_CHANNEL;
    app->decoder_setups[app->decoder].inputs[find_item(item)] = channel;
    vgm_bench_show_pin(item, channel);
}

static void option_changed(VariableItem* item) {
    VgmBench* app = variable_item_get_context(item);
    const BenchDecoder* decoder = bench_decoders_get(app->decoders, app->decoder);
    const uint8_t option = find_item(item) - decoder->input_count;
    const uint8_t value = variable_item_get_current_value_index(item);
    app->decoder_setups[app->decoder].options[option] = value;
    variable_item_set_current_value_text(item, decoder->options[option].values[value]);
}

// The captured channels in their order, and each option's first choice
static void set_defaults(VgmBench* app, const BenchDecoder* decoder, BenchDecoderSetup* setup) {
    uint8_t channel = 0;
    for(uint8_t i = 0; i < decoder->input_count; i++) {
        while(channel < BENCH_CHANNELS && !(app->capture.channels & (1u << channel)))
            channel++;
        const bool none = channel >= BENCH_CHANNELS;
        setup->inputs[i] = none ? (decoder->inputs[i].optional ? BENCH_DECODER_NO_CHANNEL : 0) :
                                  channel++;
    }
    for(uint8_t i = 0; i < decoder->option_count; i++) {
        setup->options[i] = decoder->options[i].initial;
    }
    setup->known = true;
}

void vgm_bench_scene_decode_setup_on_enter(void* context) {
    VgmBench* app = context;
    const BenchDecoder* decoder = bench_decoders_get(app->decoders, app->decoder);
    BenchDecoderSetup* setup = &app->decoder_setups[app->decoder];
    if(!setup->known) set_defaults(app, decoder, setup);

    variable_item_list_set_header(app->list, decoder->name);
    variable_item_list_add(app->list, "Decode", 1, NULL, app);
    memset(items, 0, sizeof(items));
    for(uint8_t i = 0; i < decoder->input_count; i++) {
        items[i] = vgm_bench_add_pin(
            app,
            decoder->inputs[i].name,
            input_changed,
            setup->inputs[i],
            decoder->inputs[i].optional);
    }
    for(uint8_t i = 0; i < decoder->option_count; i++) {
        const BenchDecoderOption* option = &decoder->options[i];
        items[decoder->input_count + i] = vgm_bench_add_choice(
            app, option->name, option->values, option->count, option_changed, setup->options[i]);
    }
    variable_item_list_set_enter_callback(app->list, vgm_bench_list_entered, app);
    variable_item_list_set_selected_item(app->list, 0);
    view_dispatcher_switch_to_view(app->view_dispatcher, VgmBenchViewList);
}

static void decode(VgmBench* app) {
    const BenchDecoder* decoder = bench_decoders_get(app->decoders, app->decoder);
    const BenchDecoderSetup* setup = &app->decoder_setups[app->decoder];
    for(uint8_t i = 0; i < decoder->input_count; i++) {
        const uint8_t channel = setup->inputs[i];
        if(channel < BENCH_CHANNELS && !(app->capture.channels & (1u << channel))) {
            char text[48];
            snprintf(
                text, sizeof(text), "GPIO %s is not\nin this capture.", bench_pin_names[channel]);
            vgm_bench_show(app, decoder->inputs[i].name, text);
            return;
        }
    }
    note_list_set(app->note_list, NULL, NULL, 0);
    const char* error =
        bench_decode(decoder, &app->capture, setup->inputs, setup->options, &app->decoded);
    if(error) {
        vgm_bench_show(app, "Can't decode", error);
        return;
    }
    note_list_set(app->note_list, &app->capture, &app->decoded, app->capture.trigger);
    scene_manager_next_scene(app->scene_manager, VgmBenchSceneDecodeList);
}

bool vgm_bench_scene_decode_setup_on_event(void* context, SceneManagerEvent event) {
    VgmBench* app = context;
    if(event.type != SceneManagerEventTypeCustom) return false;
    if(event.event == 0) decode(app);
    return true;
}

void vgm_bench_scene_decode_setup_on_exit(void* context) {
    VgmBench* app = context;
    variable_item_list_reset(app->list);
    variable_item_list_set_header(app->list, NULL);
}
