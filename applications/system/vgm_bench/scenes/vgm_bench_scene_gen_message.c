#include "../vgm_bench_i.h"

#define PINS_MAX   3
#define SPEEDS_MAX 11

typedef struct {
    const char* name;
    uint8_t pin_count;
    const char* pins[PINS_MAX];
    bool last_optional;
    uint8_t speed_count;
    uint32_t speeds[SPEEDS_MAX];
    const char* mode;
    uint8_t mode_count;
} Kind;

static const Kind kinds[BenchMessageCount] = {
    [BenchMessageUart] =
        {.name = "UART",
         .pin_count = 1,
         .pins = {"Pin"},
         .speed_count = 11,
         .speeds = {300, 1200, 9600, 19200, 38400, 57600, 115200, 230400, 460800, 921600, 1000000},
         .mode = "Format",
         .mode_count = 5},
    [BenchMessageI2c] =
        {.name = "I2C",
         .pin_count = 2,
         .pins = {"SCL", "SDA"},
         .speed_count = 4,
         .speeds = {10000, 100000, 400000, 1000000},
         .mode = "Address",
         .mode_count = 128},
    [BenchMessageSpi] =
        {.name = "SPI",
         .pin_count = 3,
         .pins = {"SCK", "MOSI", "CS"},
         .last_optional = true,
         .speed_count = 7,
         .speeds = {10000, 100000, 500000, 1000000, 2000000, 5000000, 10000000},
         .mode = "Mode",
         .mode_count = 4},
};

static const char* const uart_formats[] = {"8N1", "8E1", "8O1", "7E1", "8N2"};
static const char* const repeat_names[] = {"Once", "No pause", "10 ms", "100 ms", "1 s"};
static const uint16_t repeat_pauses[] = {0, 0, 10, 100, 1000};

// Items: Start, Data, the pins, Speed, the mode, Repeat
#define ITEM_START 0
#define ITEM_DATA  1
#define ITEM_PINS  2

static VariableItem* pin_items[PINS_MAX];

static void pin_changed(VariableItem* item) {
    VgmBench* app = variable_item_get_context(item);
    const uint8_t value = variable_item_get_current_value_index(item);
    const uint8_t channel = value < BENCH_CHANNELS ? value : BENCH_DECODER_NO_CHANNEL;
    for(uint8_t i = 0; i < PINS_MAX; i++) {
        if(pin_items[i] == item) app->messages[app->message].channels[i] = channel;
    }
    vgm_bench_show_pin(item, channel);
}

static void show_speed(VariableItem* item, uint32_t speed) {
    char text[24];
    if(speed % 1000) {
        snprintf(text, sizeof(text), "%lu", speed);
    } else {
        bench_format_rate(text, sizeof(text), speed);
    }
    variable_item_set_current_value_text(item, text);
}

static void speed_changed(VariableItem* item) {
    VgmBench* app = variable_item_get_context(item);
    const uint8_t value = variable_item_get_current_value_index(item);
    app->messages[app->message].speed = value;
    show_speed(item, kinds[app->message].speeds[value]);
}

static void show_mode(VgmBench* app, VariableItem* item) {
    const uint8_t mode = app->messages[app->message].mode;
    char text[8];
    if(app->message == BenchMessageUart) {
        strlcpy(text, uart_formats[mode], sizeof(text));
    } else {
        snprintf(text, sizeof(text), app->message == BenchMessageI2c ? "0x%02X" : "%u", mode);
    }
    variable_item_set_current_value_text(item, text);
}

static void mode_changed(VariableItem* item) {
    VgmBench* app = variable_item_get_context(item);
    app->messages[app->message].mode = variable_item_get_current_value_index(item);
    show_mode(app, item);
}

static void repeat_changed(VariableItem* item) {
    VgmBench* app = variable_item_get_context(item);
    const uint8_t value = variable_item_get_current_value_index(item);
    app->messages[app->message].repeat = value;
    variable_item_set_current_value_text(item, repeat_names[value]);
}

static void show_data(VgmBench* app, VariableItem* item) {
    const BenchMessageSetup* message = &app->messages[app->message];
    char text[16];
    if(app->message == BenchMessageUart) {
        strlcpy(text, (const char*)message->data, 9);
        if(message->size > 8) strlcat(text, "...", sizeof(text));
    } else {
        size_t used = 0;
        text[0] = '\0';
        for(uint8_t i = 0; i < 3 && i < message->size; i++) {
            used += snprintf(text + used, sizeof(text) - used, "%02X ", message->data[i]);
        }
        if(message->size > 3) strlcat(text, "...", sizeof(text));
    }
    variable_item_set_current_value_text(item, text);
}

void vgm_bench_scene_gen_message_on_enter(void* context) {
    VgmBench* app = context;
    const Kind* kind = &kinds[app->message];
    const BenchMessageSetup* message = &app->messages[app->message];
    VariableItemList* list = app->list;
    variable_item_list_set_header(list, kind->name);
    variable_item_list_add(list, "Start", 1, NULL, app);
    show_data(app, variable_item_list_add(list, "Data", 1, NULL, app));
    memset(pin_items, 0, sizeof(pin_items));
    for(uint8_t i = 0; i < kind->pin_count; i++) {
        pin_items[i] = vgm_bench_add_pin(
            app,
            kind->pins[i],
            pin_changed,
            message->channels[i],
            kind->last_optional && i + 1 == kind->pin_count);
    }
    VariableItem* item =
        variable_item_list_add(list, "Speed", kind->speed_count, speed_changed, app);
    variable_item_set_current_value_index(item, message->speed);
    show_speed(item, kind->speeds[message->speed]);
    item = variable_item_list_add(list, kind->mode, kind->mode_count, mode_changed, app);
    variable_item_set_current_value_index(item, message->mode);
    show_mode(app, item);
    vgm_bench_add_choice(
        app, "Repeat", repeat_names, COUNT_OF(repeat_names), repeat_changed, message->repeat);
    variable_item_list_set_enter_callback(list, vgm_bench_list_entered, app);
    variable_item_list_set_selected_item(
        list, scene_manager_get_scene_state(app->scene_manager, VgmBenchSceneGenMessage));
    view_dispatcher_switch_to_view(app->view_dispatcher, VgmBenchViewList);
}

static void start(VgmBench* app) {
    const BenchMessageSetup* message = &app->messages[app->message];
    const uint32_t speed = kinds[app->message].speeds[message->speed];
    const uint8_t flags = message->repeat ? BENCH_LINK_LOOP : 0;
    const uint16_t pause = repeat_pauses[message->repeat];
    BenchClient* client = app->client;
    if(app->message == BenchMessageUart) {
        const char* format = uart_formats[message->mode];
        bench_client_begin(client, BenchLinkGenUart);
        bench_client_put(client, message->channels[0], 1);
        bench_client_put(client, flags, 1);
        bench_client_put(client, speed, 4);
        bench_client_put(client, format[0] - '0', 1);
        bench_client_put(client, format[1], 1);
        bench_client_put(client, format[2] - '0', 1);
        bench_client_put(client, pause, 2);
    } else if(app->message == BenchMessageI2c) {
        bench_client_begin(client, BenchLinkGenI2c);
        bench_client_put(client, message->channels[0], 1);
        bench_client_put(client, message->channels[1], 1);
        bench_client_put(client, flags, 1);
        bench_client_put(client, speed, 4);
        bench_client_put(client, message->mode, 1);
        bench_client_put(client, pause, 2);
    } else {
        bench_client_begin(client, BenchLinkGenSpi);
        bench_client_put_bytes(client, message->channels, 3);
        bench_client_put(client, message->mode, 1);
        bench_client_put(client, flags, 1);
        bench_client_put(client, speed, 4);
        bench_client_put(client, pause, 2);
    }
    bench_client_put_bytes(client, message->data, message->size);
    const BenchLinkStatus status = bench_client_send(client);
    if(status != BenchLinkOk) {
        vgm_bench_show(
            app,
            "No output",
            status == BenchLinkBadRequest ? "Each signal needs\na pin of its own." :
                                            bench_client_error(status));
        return;
    }
    app->generating = flags != 0;
    vgm_bench_show(
        app,
        flags ? "Running" : "Sent",
        flags ? "It repeats until you stop it\nor leave the app." : "Once.");
}

bool vgm_bench_scene_gen_message_on_event(void* context, SceneManagerEvent event) {
    VgmBench* app = context;
    if(event.type != SceneManagerEventTypeCustom) return false;
    if(event.event == ITEM_START) {
        if(vgm_bench_is_ready(app)) start(app);
    } else if(event.event == ITEM_DATA) {
        scene_manager_set_scene_state(app->scene_manager, VgmBenchSceneGenInput, false);
        scene_manager_next_scene(app->scene_manager, VgmBenchSceneGenInput);
    }
    return true;
}

void vgm_bench_scene_gen_message_on_exit(void* context) {
    VgmBench* app = context;
    scene_manager_set_scene_state(
        app->scene_manager,
        VgmBenchSceneGenMessage,
        variable_item_list_get_selected_item_index(app->list));
    variable_item_list_reset(app->list);
    variable_item_list_set_header(app->list, NULL);
}
