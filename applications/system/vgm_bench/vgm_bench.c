#include "vgm_bench_i.h"

#define TICK_MS 50

void vgm_bench_show(VgmBench* app, const char* header, const char* text) {
    app->message_header = header;
    strlcpy(app->message_text, text, sizeof(app->message_text));
    scene_manager_next_scene(app->scene_manager, VgmBenchSceneMessage);
}

bool vgm_bench_is_ready(VgmBench* app) {
    const char* problem = bench_client_problem(app->client);
    if(problem) vgm_bench_show(app, "No module", problem);
    return !problem;
}

void vgm_bench_forget(VgmBench* app) {
    wave_view_set_capture(app->wave_view, NULL, NULL);
    note_list_set(app->note_list, NULL, NULL, 0);
    bench_decoded_clear(&app->decoded);
    bench_capture_clear(&app->capture);
    app->capture_cut = false;
}

void vgm_bench_show_pin(VariableItem* item, uint8_t channel) {
    char text[12] = "None";
    if(channel < BENCH_CHANNELS) {
        snprintf(text, sizeof(text), "GPIO %s", bench_pin_names[channel]);
    }
    variable_item_set_current_value_text(item, text);
}

VariableItem* vgm_bench_add_pin(
    VgmBench* app,
    const char* label,
    VariableItemChangeCallback changed,
    uint8_t channel,
    bool extra) {
    VariableItem* item =
        variable_item_list_add(app->list, label, BENCH_CHANNELS + extra, changed, app);
    variable_item_set_current_value_index(item, MIN(channel, BENCH_CHANNELS));
    vgm_bench_show_pin(item, channel);
    return item;
}

VariableItem* vgm_bench_add_choice(
    VgmBench* app,
    const char* label,
    const char* const* names,
    uint8_t count,
    VariableItemChangeCallback changed,
    uint8_t value) {
    VariableItem* item = variable_item_list_add(app->list, label, count, changed, app);
    variable_item_set_current_value_index(item, value);
    variable_item_set_current_value_text(item, names[value]);
    return item;
}

void vgm_bench_list_entered(void* context, uint32_t index) {
    VgmBench* app = context;
    view_dispatcher_send_custom_event(app->view_dispatcher, index);
}

void vgm_bench_submenu_chosen(void* context, uint32_t index) {
    vgm_bench_list_entered(context, index);
}

static bool custom_event(void* context, uint32_t event) {
    VgmBench* app = context;
    return scene_manager_handle_custom_event(app->scene_manager, event);
}

static bool back_event(void* context) {
    VgmBench* app = context;
    return scene_manager_handle_back_event(app->scene_manager);
}

static void tick_event(void* context) {
    VgmBench* app = context;
    scene_manager_handle_tick_event(app->scene_manager);
}

static VgmBench* vgm_bench_alloc(void) {
    VgmBench* app = malloc(sizeof(VgmBench));
    app->client = bench_client_alloc();

    app->view_dispatcher = view_dispatcher_alloc();
    app->scene_manager = scene_manager_alloc(&vgm_bench_scene_handlers, app);
    view_dispatcher_set_event_callback_context(app->view_dispatcher, app);
    view_dispatcher_set_custom_event_callback(app->view_dispatcher, custom_event);
    view_dispatcher_set_navigation_event_callback(app->view_dispatcher, back_event);
    view_dispatcher_set_tick_event_callback(app->view_dispatcher, tick_event, TICK_MS);

#define ADD_VIEW(field, id, alloc, get_view) \
    app->field = alloc();                    \
    view_dispatcher_add_view(app->view_dispatcher, VgmBenchView##id, get_view(app->field))
    ADD_VIEW(submenu, Submenu, submenu_alloc, submenu_get_view);
    ADD_VIEW(list, List, variable_item_list_alloc, variable_item_list_get_view);
    ADD_VIEW(dialog, Dialog, dialog_ex_alloc, dialog_ex_get_view);
    ADD_VIEW(text_input, Text, text_input_alloc, text_input_get_view);
    ADD_VIEW(byte_input, Bytes, byte_input_alloc, byte_input_get_view);
    ADD_VIEW(number_input, Number, number_input_alloc, number_input_get_view);
    ADD_VIEW(wave_view, Wave, wave_view_alloc, wave_view_get_view);
    ADD_VIEW(note_list, Notes, note_list_alloc, note_list_get_view);
    ADD_VIEW(scope_view, Scope, scope_view_alloc, scope_view_get_view);
    ADD_VIEW(remote_view, Remote, remote_view_alloc, remote_view_get_view);
#undef ADD_VIEW

    // What to start with: a UART at 115200 on the first pin
    app->logic = (BenchLogicSetup){.pins = 2, .rate = 9, .length = 3, .trigger = 2, .before = 1};
    app->scope = (BenchScopeSetup){.trigger = 1, .division = 4, .level = 2048};
    app->pwm = (BenchPwmSetup){.channel = 3, .frequency = 1000, .duty = 50};
    app->messages[BenchMessageUart] =
        (BenchMessageSetup){.channels = {0}, .speed = 6, .repeat = 2, .size = 5};
    memcpy(app->messages[BenchMessageUart].data, "Hello", 5);
    app->messages[BenchMessageI2c] = (BenchMessageSetup){
        .channels = {1, 2}, .speed = 1, .mode = 0x3C, .repeat = 2, .data = {0x00}, .size = 1};
    app->messages[BenchMessageSpi] = (BenchMessageSetup){
        .channels = {4, 5, 6}, .speed = 2, .repeat = 2, .data = {0x9F, 0x00}, .size = 2};
    return app;
}

static void vgm_bench_free(VgmBench* app) {
    // Leave no pin driven, and the module's memory to others.
    if(!bench_client_problem(app->client)) {
        static const BenchLinkOp ops[] = {
            BenchLinkGenStop, BenchLinkScopeStop, BenchLinkLogicFree};
        for(size_t i = 0; i < COUNT_OF(ops); i++) {
            bench_client_begin(app->client, ops[i]);
            bench_client_send(app->client);
        }
    }

    vgm_bench_forget(app);
    for(VgmBenchView id = 0; id < VgmBenchViewCount; id++) {
        view_dispatcher_remove_view(app->view_dispatcher, id);
    }
    submenu_free(app->submenu);
    variable_item_list_free(app->list);
    dialog_ex_free(app->dialog);
    text_input_free(app->text_input);
    byte_input_free(app->byte_input);
    number_input_free(app->number_input);
    wave_view_free(app->wave_view);
    note_list_free(app->note_list);
    scope_view_free(app->scope_view);
    remote_view_free(app->remote_view);
    scene_manager_free(app->scene_manager);
    view_dispatcher_free(app->view_dispatcher);
    if(app->decoders) bench_decoders_free(app->decoders);
    bench_client_free(app->client);
    free(app);
}

int32_t vgm_bench_app(void* p) {
    UNUSED(p);
    VgmBench* app = vgm_bench_alloc();
    Gui* gui = furi_record_open(RECORD_GUI);
    view_dispatcher_attach_to_gui(app->view_dispatcher, gui, ViewDispatcherTypeFullscreen);
    scene_manager_next_scene(app->scene_manager, VgmBenchSceneWarning);
    view_dispatcher_run(app->view_dispatcher);
    vgm_bench_free(app);
    furi_record_close(RECORD_GUI);
    return 0;
}
