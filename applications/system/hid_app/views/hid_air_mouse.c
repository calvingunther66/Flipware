#include "hid_air_mouse.h"
#include <gui/elements.h>
#include <furi_hal_rtc.h>
#include <icm42688p/ICM42688P.h>
#include "../hid.h"

#include "hid_icons.h"

#define SAMPLE_MS 10
#ifdef HID_TRANSPORT_BLE
#define REPORT_MS 30 // Bluetooth has room for no more
#else
#define REPORT_MS SAMPLE_MS
#endif
#define CALIBRATION_SAMPLES 64
// In degrees per second. What is slower is a hand's tremble, or the sensor's drift.
#define DEAD_ZONE           0.4f

// Steps of the pointer for a degree
static const float speeds[] = {6.f, 10.f, 16.f, 24.f, 36.f};

typedef enum {
    HidAirMouseStateCalibrating,
    HidAirMouseStateActive,
    HidAirMouseStateNoSensor,
} HidAirMouseState;

typedef enum {
    HidAirMouseCmdPress,
    HidAirMouseCmdRelease,
    HidAirMouseCmdScroll,
    HidAirMouseCmdStop,
} HidAirMouseCmdType;

typedef struct {
    HidAirMouseCmdType type;
    int8_t value;
} HidAirMouseCmd;

struct HidAirMouse {
    View* view;
    Hid* hid;
    // Everything goes to the computer from this thread, so that a click and a
    // movement don't get into each other's way
    FuriThread* thread;
    FuriMessageQueue* commands;
    volatile uint8_t speed;
};

typedef struct {
    HidAirMouseState state;
    uint8_t speed;
    bool left_pressed;
    bool connected;
} HidAirMouseModel;

static void hid_air_mouse_draw_callback(Canvas* canvas, void* context) {
    furi_assert(context);
    const HidAirMouseModel* model = context;

#ifdef HID_SHOWS_CONNECTION
    canvas_draw_icon(
        canvas, 0, 0, model->connected ? &HID_ICON_CONNECTED : &HID_ICON_DISCONNECTED);
#endif
    canvas_set_font(canvas, FontPrimary);
    elements_multiline_text_aligned(canvas, 17, 3, AlignLeft, AlignTop, "Air Mouse");
    canvas_set_font(canvas, FontSecondary);

    if(model->state == HidAirMouseStateNoSensor) {
        elements_multiline_text_aligned(
            canvas,
            64,
            24,
            AlignCenter,
            AlignTop,
            "Attach the Video Game Module,\nthen open this again");
    } else if(model->state == HidAirMouseStateCalibrating) {
        elements_multiline_text_aligned(
            canvas, 64, 28, AlignCenter, AlignTop, "Hold the Flipper still...");
    } else {
        // Up and down scroll, left and right are the speed, OK clicks
        canvas_draw_icon(canvas, 2, 21, &I_ButtonUp_7x4);
        canvas_draw_icon(canvas, 2, 27, &I_ButtonDown_7x4);
        canvas_draw_str(canvas, 13, 30, "Scroll");
        canvas_draw_icon(canvas, 1, 35, &I_ButtonLeft_4x7);
        canvas_draw_icon(canvas, 6, 35, &I_ButtonRight_4x7);
        canvas_draw_str(canvas, 13, 42, "Speed");
        for(size_t i = 0; i < COUNT_OF(speeds); i++) {
            if(i <= model->speed) {
                canvas_draw_box(canvas, 46 + i * 5, 41 - i, 4, 1 + i);
            } else {
                canvas_draw_dot(canvas, 47 + i * 5, 41);
            }
        }

        if(model->left_pressed) {
            canvas_set_bitmap_mode(canvas, true);
            canvas_draw_icon(canvas, 85, 22, &I_Pressed_Button_19x19);
            canvas_set_bitmap_mode(canvas, false);
            canvas_set_color(canvas, ColorWhite);
        }
        canvas_draw_icon(canvas, 90, 27, &I_Left_mouse_icon_9x9);
        canvas_set_color(canvas, ColorBlack);
        canvas_draw_icon(canvas, 112, 27, &I_Right_mouse_icon_9x9);
    }

    canvas_draw_icon(canvas, 0, 54, &I_Pin_back_arrow_10x8);
    elements_multiline_text_aligned(canvas, 13, 62, AlignLeft, AlignBottom, "Hold to exit");
}

static float hid_air_mouse_quiet(float rate) {
    return fabsf(rate) < DEAD_ZONE ? 0.f : rate;
}

// Sends the whole steps of `steps`, and leaves the rest of it for the next time
static int8_t hid_air_mouse_take(float* steps) {
    const int8_t whole = (int8_t)CLAMP(*steps, 127.f, -127.f);
    *steps -= whole;
    // What doesn't fit is lost: a pointer that goes on after the hand is worse
    *steps = CLAMP(*steps, 1.f, -1.f);
    return whole;
}

static void hid_air_mouse_run(HidAirMouse* instance, ICM42688P* sensor) {
    ICM42688PRawData raw;
    ICM42688PScaledData gyro, accel;
    ICM42688PScaledData rest = {0};
    icm42688p_accel_config(sensor, AccelFullScale4G, DataRate200Hz);
    icm42688p_gyro_config(sensor, GyroFullScale1000DPS, DataRate200Hz);
    furi_delay_ms(50);

    for(size_t i = 0; i < CALIBRATION_SAMPLES; i++) {
        icm42688p_read_gyro_raw(sensor, &raw);
        icm42688p_apply_scale(&raw, icm42688p_gyro_get_full_scale(sensor), &gyro);
        rest.x += gyro.x / CALIBRATION_SAMPLES;
        rest.y += gyro.y / CALIBRATION_SAMPLES;
        rest.z += gyro.z / CALIBRATION_SAMPLES;
        furi_delay_ms(5);
    }
    with_view_model(
        instance->view, HidAirMouseModel * model, { model->state = HidAirMouseStateActive; }, true);

    const float side = furi_hal_rtc_is_flag_set(FuriHalRtcFlagHandOrient) ? -1.f : 1.f;
    ICM42688PScaledData up = {0};
    float x = 0.f, y = 0.f;
    uint32_t next = furi_get_tick();
    uint32_t report = next;
    while(true) {
        HidAirMouseCmd cmd;
        const uint32_t now = furi_get_tick();
        const uint32_t wait = (int32_t)(next - now) > 0 ? next - now : 0;
        if(furi_message_queue_get(instance->commands, &cmd, wait) == FuriStatusOk) {
            if(cmd.type == HidAirMouseCmdStop) {
                break;
            } else if(cmd.type == HidAirMouseCmdPress) {
                hid_hal_mouse_press(instance->hid, cmd.value);
            } else if(cmd.type == HidAirMouseCmdRelease) {
                hid_hal_mouse_release(instance->hid, cmd.value);
            } else {
                hid_hal_mouse_scroll(instance->hid, cmd.value);
            }
            continue;
        }

        // A slow computer: this many samples were missed
        const uint32_t late = furi_get_tick() - next;
        const float seconds = (SAMPLE_MS + late) / 1000.f;
        next += SAMPLE_MS + late;

        icm42688p_read_gyro_raw(sensor, &raw);
        icm42688p_apply_scale(&raw, icm42688p_gyro_get_full_scale(sensor), &gyro);
        icm42688p_read_accel_raw(sensor, &raw);
        icm42688p_apply_scale(&raw, icm42688p_accel_get_full_scale(sensor), &accel);
        gyro.x -= rest.x;
        gyro.y -= rest.y;
        gyro.z -= rest.z;

        // Where up is, so that left stays left when the Flipper is held tilted
        const float share = up.x == 0.f && up.y == 0.f && up.z == 0.f ? 1.f : 0.05f;
        up.x += (accel.x - up.x) * share;
        up.y += (accel.y - up.y) * share;
        up.z += (accel.z - up.z) * share;
        const float length = sqrtf(up.x * up.x + up.y * up.y + up.z * up.z);
        const float across = sqrtf(up.y * up.y + up.z * up.z);
        // Too steep to tell left from right
        if(length < 0.1f || across < length * 0.25f) continue;

        const float turn = (gyro.x * up.x + gyro.y * up.y + gyro.z * up.z) / length;
        const float nod = (gyro.y * up.z - gyro.z * up.y) / across;
        const float steps = speeds[instance->speed] * seconds;
        x -= hid_air_mouse_quiet(turn) * steps;
        y += hid_air_mouse_quiet(nod) * steps * side;

        if(furi_get_tick() - report < REPORT_MS - 1) continue;
        report = furi_get_tick();
        const int8_t dx = hid_air_mouse_take(&x);
        const int8_t dy = hid_air_mouse_take(&y);
        if(dx || dy) hid_hal_mouse_move(instance->hid, dx, dy);
    }
    hid_hal_mouse_release_all(instance->hid);
}

static int32_t hid_air_mouse_thread(void* context) {
    HidAirMouse* instance = context;
    FuriHalSpiBusHandle spi = furi_hal_spi_bus_handle_external;
    spi.cs = &gpio_ext_pc3;
    ICM42688P* sensor = icm42688p_alloc(&spi, &gpio_ext_pb2);
    if(icm42688p_init(sensor)) {
        hid_air_mouse_run(instance, sensor);
    } else {
        with_view_model(
            instance->view,
            HidAirMouseModel * model,
            { model->state = HidAirMouseStateNoSensor; },
            true);
    }
    icm42688p_deinit(sensor);
    icm42688p_free(sensor);
    return 0;
}

static void hid_air_mouse_enter_callback(void* context) {
    HidAirMouse* instance = context;
    with_view_model(
        instance->view,
        HidAirMouseModel * model,
        {
            model->state = HidAirMouseStateCalibrating;
            model->left_pressed = false;
            model->speed = instance->speed;
        },
        true);
    furi_message_queue_reset(instance->commands);
    instance->thread = furi_thread_alloc_ex("HidAirMouse", 2048, hid_air_mouse_thread, instance);
    furi_thread_start(instance->thread);
}

static void hid_air_mouse_send(HidAirMouse* instance, HidAirMouseCmdType type, int8_t value) {
    const HidAirMouseCmd cmd = {.type = type, .value = value};
    furi_message_queue_put(instance->commands, &cmd, 0);
}

static void hid_air_mouse_exit_callback(void* context) {
    HidAirMouse* instance = context;
    furi_message_queue_reset(instance->commands);
    hid_air_mouse_send(instance, HidAirMouseCmdStop, 0);
    furi_thread_join(instance->thread);
    furi_thread_free(instance->thread);
    instance->thread = NULL;
}

static bool hid_air_mouse_input_callback(InputEvent* event, void* context) {
    furi_assert(context);
    HidAirMouse* instance = context;
    const bool step = event->type == InputTypeShort || event->type == InputTypeRepeat;

    if(event->key == InputKeyBack) {
        if(event->type == InputTypeLong) return false;
        if(event->type == InputTypeShort) {
            hid_air_mouse_send(instance, HidAirMouseCmdPress, HID_MOUSE_BTN_RIGHT);
            hid_air_mouse_send(instance, HidAirMouseCmdRelease, HID_MOUSE_BTN_RIGHT);
        }
    } else if(event->key == InputKeyOk) {
        if(event->type == InputTypePress || event->type == InputTypeRelease) {
            const bool press = event->type == InputTypePress;
            hid_air_mouse_send(
                instance, press ? HidAirMouseCmdPress : HidAirMouseCmdRelease, HID_MOUSE_BTN_LEFT);
            with_view_model(
                instance->view, HidAirMouseModel * model, { model->left_pressed = press; }, true);
        }
    } else if(event->key == InputKeyUp || event->key == InputKeyDown) {
        if(step) {
            hid_air_mouse_send(instance, HidAirMouseCmdScroll, event->key == InputKeyUp ? 1 : -1);
        }
    } else if(step) {
        if(event->key == InputKeyRight && instance->speed + 1U < COUNT_OF(speeds)) {
            instance->speed++;
        } else if(event->key == InputKeyLeft && instance->speed) {
            instance->speed--;
        }
        with_view_model(
            instance->view, HidAirMouseModel * model, { model->speed = instance->speed; }, true);
    }
    return true;
}

HidAirMouse* hid_air_mouse_alloc(Hid* hid) {
    HidAirMouse* instance = malloc(sizeof(HidAirMouse));
    instance->hid = hid;
    instance->speed = COUNT_OF(speeds) / 2;
    instance->commands = furi_message_queue_alloc(16, sizeof(HidAirMouseCmd));
    instance->view = view_alloc();
    view_set_context(instance->view, instance);
    view_allocate_model(instance->view, ViewModelTypeLocking, sizeof(HidAirMouseModel));
    view_set_draw_callback(instance->view, hid_air_mouse_draw_callback);
    view_set_input_callback(instance->view, hid_air_mouse_input_callback);
    view_set_enter_callback(instance->view, hid_air_mouse_enter_callback);
    view_set_exit_callback(instance->view, hid_air_mouse_exit_callback);
    return instance;
}

void hid_air_mouse_free(HidAirMouse* instance) {
    furi_assert(instance);
    view_free(instance->view);
    furi_message_queue_free(instance->commands);
    free(instance);
}

View* hid_air_mouse_get_view(HidAirMouse* instance) {
    furi_assert(instance);
    return instance->view;
}

void hid_air_mouse_set_connected_status(HidAirMouse* instance, bool connected) {
    furi_assert(instance);
    with_view_model(
        instance->view, HidAirMouseModel * model, { model->connected = connected; }, true);
}
