#include "../vgm_bench_i.h"

// Enters what the generator is to do: with state true the frequency of the
// PWM, else the data of the message. For bytes the length comes first.

typedef enum {
    InputDone,
    InputLength,
} InputEventId;

static uint8_t length;

static void entered(void* context) {
    vgm_bench_list_entered(context, InputDone);
}

static void frequency_entered(void* context, int32_t number) {
    VgmBench* app = context;
    app->pwm.frequency = number;
    entered(context);
}

static void length_entered(void* context, int32_t number) {
    length = number;
    vgm_bench_list_entered(context, InputLength);
}

void vgm_bench_scene_gen_input_on_enter(void* context) {
    VgmBench* app = context;
    BenchMessageSetup* message = &app->messages[app->message];
    if(scene_manager_get_scene_state(app->scene_manager, VgmBenchSceneGenInput)) {
        number_input_set_header_text(app->number_input, "Hertz");
        number_input_set_result_callback(
            app->number_input, frequency_entered, app, app->pwm.frequency, 8, 63000000);
        view_dispatcher_switch_to_view(app->view_dispatcher, VgmBenchViewNumber);
    } else if(app->message == BenchMessageUart) {
        text_input_reset(app->text_input);
        text_input_set_header_text(app->text_input, "Text to send");
        text_input_set_result_callback(
            app->text_input, entered, app, (char*)message->data, BENCH_MESSAGE_SIZE + 1, false);
        view_dispatcher_switch_to_view(app->view_dispatcher, VgmBenchViewText);
    } else {
        number_input_set_header_text(app->number_input, "How many bytes?");
        number_input_set_result_callback(
            app->number_input, length_entered, app, message->size, 1, BENCH_MESSAGE_SIZE);
        view_dispatcher_switch_to_view(app->view_dispatcher, VgmBenchViewNumber);
    }
}

bool vgm_bench_scene_gen_input_on_event(void* context, SceneManagerEvent event) {
    VgmBench* app = context;
    if(event.type != SceneManagerEventTypeCustom) return false;
    BenchMessageSetup* message = &app->messages[app->message];
    if(event.event == InputLength) {
        message->size = length;
        byte_input_set_header_text(app->byte_input, "Bytes to send");
        byte_input_set_result_callback(
            app->byte_input, entered, NULL, app, message->data, message->size);
        view_dispatcher_switch_to_view(app->view_dispatcher, VgmBenchViewBytes);
        return true;
    }
    if(!scene_manager_get_scene_state(app->scene_manager, VgmBenchSceneGenInput) &&
       app->message == BenchMessageUart) {
        message->size = strlen((const char*)message->data);
    }
    scene_manager_previous_scene(app->scene_manager);
    return true;
}

void vgm_bench_scene_gen_input_on_exit(void* context) {
    UNUSED(context);
}
