#include "../../js_modules.h"
#include "../js_bus_common.h"
#include <furi.h>
#include <toolbox/path.h>
#include <coproc/coproc.h>
#include <coproc/coproc_bus.h>
#include "imu.h"

#define TAG "JsVgm"

typedef struct JsVgmInst JsVgmInst;

// What the objects from vgm.i2c(), vgm.spi() and vgm.uart() point to
typedef struct {
    JsVgmInst* vgm;
    uint8_t id; // I2C: which bus of the module
} JsVgmBus;

struct JsVgmInst {
    Imu* imu;
    bool present; // IMU answered at module load
    Coproc* coproc;
    uint32_t used_pins; // To release when the script ends
    JsVgmBus i2c[2];
    JsVgmBus spi;
    JsVgmBus uart;
    // Nothing until the script asks for edges or the UART
    uint32_t listening; // Bits of CoprocTaskType
    FuriPubSubSubscription* events;
    FuriMessageQueue* edges;
    FuriStreamBuffer* received;
};

#define JS_VGM_GPIO_TIMEOUT_MS (500UL)

static void js_vgm_get_pitch(struct mjs* mjs) {
    mjs_val_t obj_inst = mjs_get(mjs, mjs_get_this(mjs), INST_PROP_NAME, ~0);
    JsVgmInst* vgm = mjs_get_ptr(mjs, obj_inst);
    furi_assert(vgm);

    if(vgm->present) {
        mjs_return(mjs, mjs_mk_number(mjs, imu_pitch_get(vgm->imu)));
    } else {
        FURI_LOG_T(TAG, "VGM not present.");
        mjs_return(mjs, MJS_UNDEFINED);
    }
}

static void js_vgm_get_roll(struct mjs* mjs) {
    mjs_val_t obj_inst = mjs_get(mjs, mjs_get_this(mjs), INST_PROP_NAME, ~0);
    JsVgmInst* vgm = mjs_get_ptr(mjs, obj_inst);
    furi_assert(vgm);

    if(vgm->present) {
        mjs_return(mjs, mjs_mk_number(mjs, imu_roll_get(vgm->imu)));
    } else {
        FURI_LOG_T(TAG, "VGM not present.");
        mjs_return(mjs, MJS_UNDEFINED);
    }
}

static void js_vgm_get_yaw(struct mjs* mjs) {
    mjs_val_t obj_inst = mjs_get(mjs, mjs_get_this(mjs), INST_PROP_NAME, ~0);
    JsVgmInst* vgm = mjs_get_ptr(mjs, obj_inst);
    furi_assert(vgm);

    if(vgm->present) {
        mjs_return(mjs, mjs_mk_number(mjs, imu_yaw_get(vgm->imu)));
    } else {
        FURI_LOG_T(TAG, "VGM not present.");
        mjs_return(mjs, MJS_UNDEFINED);
    }
}

static float distance(float current, float start, float angle) {
    // make 0 to 359.999...
    current = (current < 0) ? current + 360 : current;
    start = (start < 0) ? start + 360 : start;

    // get max and min
    bool max_is_current = current > start;
    float max = (max_is_current) ? current : start;
    float min = (max_is_current) ? start : current;

    // get diff, check if it's greater than 180, and adjust
    float diff = max - min;
    bool diff_gt_180 = diff > 180;
    if(diff_gt_180) {
        diff = 360 - diff;
    }

    // if diff is less than angle return 0
    if(diff < angle) {
        FURI_LOG_T(TAG, "diff: %f, angle: %f", (double)diff, (double)angle);
        return 0;
    }

    // return diff with sign
    return (max_is_current ^ diff_gt_180) ? -diff : diff;
}

static void js_vgm_delta_yaw(struct mjs* mjs) {
    mjs_val_t obj_inst = mjs_get(mjs, mjs_get_this(mjs), INST_PROP_NAME, ~0);
    JsVgmInst* vgm = mjs_get_ptr(mjs, obj_inst);
    furi_assert(vgm);
    size_t num_args = mjs_nargs(mjs);
    if(num_args < 1 || num_args > 2) {
        mjs_prepend_errorf(
            mjs,
            MJS_BAD_ARGS_ERROR,
            "Invalid args. Pass (angle [, timeout]). Got %zu args.",
            num_args);
        mjs_return(mjs, MJS_UNDEFINED);
        return;
    }

    if(!vgm->present) {
        FURI_LOG_T(TAG, "VGM not present.");
        mjs_return(mjs, MJS_UNDEFINED);
        return;
    }

    double angle = mjs_get_double(mjs, mjs_arg(mjs, 0));
    if(isnan(angle)) {
        mjs_prepend_errorf(mjs, MJS_TYPE_ERROR, "Invalid arg (angle).");
        mjs_return(mjs, MJS_UNDEFINED);
        return;
    }
    uint32_t ms = (num_args == 2) ? mjs_get_int(mjs, mjs_arg(mjs, 1)) : 3000;
    uint32_t timeout = furi_get_tick() + ms;
    float initial_yaw = imu_yaw_get(vgm->imu);
    do {
        float current_yaw = imu_yaw_get(vgm->imu);
        double diff = distance(current_yaw, initial_yaw, angle);
        if(diff != 0) {
            mjs_return(mjs, mjs_mk_number(mjs, diff));
            return;
        }
        furi_delay_ms(100);
    } while(furi_get_tick() < timeout);

    mjs_return(mjs, mjs_mk_number(mjs, 0));
}

// Whether a module is attached and its link is up (what offload needs).
static void js_vgm_present(struct mjs* mjs) {
    JsVgmInst* vgm = JS_GET_CONTEXT(mjs);
    furi_assert(vgm);
    mjs_return(mjs, mjs_mk_boolean(mjs, coproc_is_available(vgm->coproc)));
}

static const char* js_vgm_gpio_status_name(uint8_t status) {
    switch(status) {
    case CoprocGpioStatusBadPin:
        return "not a VGM breakout pin (16, 17, 21-29)";
    case CoprocGpioStatusBadOp:
        return "unknown op";
    case CoprocGpioStatusBadArg:
        return "bad argument";
    case CoprocGpioStatusNoAdc:
        return "pin has no ADC (26-29 only)";
    case CoprocGpioStatusNotOutput:
        return "pin is not an output, call gpioMode(pin, \"out\") first";
    default:
        return "unknown status";
    }
}

// Runs one CoprocTaskGpio record. Pin comes from arg 0. On any failure it
// sets a JS error and returns false; the caller must then just return.
static bool js_vgm_gpio_run(struct mjs* mjs, uint8_t op, uint8_t arg, uint16_t* value) {
    JsVgmInst* vgm = JS_GET_CONTEXT(mjs);
    furi_assert(vgm);

    mjs_val_t pin_arg = mjs_arg(mjs, 0);
    if(!mjs_is_number(pin_arg)) {
        JS_ERROR_AND_RETURN_VAL(mjs, MJS_BAD_ARGS_ERROR, false, "pin must be a number");
    }
    const int pin = mjs_get_int(mjs, pin_arg);
    if(pin < 0 || pin > 255) {
        JS_ERROR_AND_RETURN_VAL(mjs, MJS_BAD_ARGS_ERROR, false, "pin out of range");
    }

    // The pin is passed through as is: the VGM's whitelist decides.
    const uint8_t record[COPROC_GPIO_RECORD_SIZE] = {op, (uint8_t)pin, arg};
    uint8_t result[COPROC_GPIO_RECORD_SIZE] = {0};
    size_t result_size = sizeof(result);
    const bool ok = coproc_run(
        vgm->coproc,
        CoprocTaskGpio,
        record,
        sizeof(record),
        result,
        &result_size,
        JS_VGM_GPIO_TIMEOUT_MS,
        NULL);
    if(!ok || result_size != COPROC_GPIO_RECORD_SIZE) {
        JS_ERROR_AND_RETURN_VAL(mjs, MJS_INTERNAL_ERROR, false, "no answer from the VGM");
    }
    if(result[0] != CoprocGpioStatusOk) {
        JS_ERROR_AND_RETURN_VAL(
            mjs, MJS_BAD_ARGS_ERROR, false, "GPIO %d: %s", pin, js_vgm_gpio_status_name(result[0]));
    }

    if(value) *value = (uint16_t)(result[1] | (result[2] << 8));
    return true;
}

static void js_vgm_gpio_mode(struct mjs* mjs) {
    mjs_val_t mode_arg = mjs_arg(mjs, 1);
    if(mjs_nargs(mjs) != 2 || !mjs_is_string(mode_arg)) {
        JS_ERROR_AND_RETURN(
            mjs, MJS_BAD_ARGS_ERROR, "Pass (pin, \"in\" | \"out\" | \"up\" | \"down\")");
    }
    const char* mode_str = mjs_get_cstring(mjs, &mode_arg);
    uint8_t mode;
    if(!strcmp(mode_str, "in")) {
        mode = CoprocGpioModeInput;
    } else if(!strcmp(mode_str, "out")) {
        mode = CoprocGpioModeOutput;
    } else if(!strcmp(mode_str, "up")) {
        mode = CoprocGpioModePullUp;
    } else if(!strcmp(mode_str, "down")) {
        mode = CoprocGpioModePullDown;
    } else {
        JS_ERROR_AND_RETURN(mjs, MJS_BAD_ARGS_ERROR, "mode must be in, out, up or down");
    }

    if(!js_vgm_gpio_run(mjs, CoprocGpioOpMode, mode, NULL)) return;
    mjs_return(mjs, MJS_UNDEFINED);
}

static void js_vgm_gpio_write(struct mjs* mjs) {
    mjs_val_t level_arg = mjs_arg(mjs, 1);
    if(mjs_nargs(mjs) != 2 || !(mjs_is_boolean(level_arg) || mjs_is_number(level_arg))) {
        JS_ERROR_AND_RETURN(mjs, MJS_BAD_ARGS_ERROR, "Pass (pin, level: boolean)");
    }
    const bool level = mjs_is_boolean(level_arg) ? mjs_get_bool(mjs, level_arg) :
                                                   mjs_get_int(mjs, level_arg) != 0;

    if(!js_vgm_gpio_run(mjs, CoprocGpioOpWrite, level ? 1 : 0, NULL)) return;
    mjs_return(mjs, MJS_UNDEFINED);
}

static void js_vgm_gpio_read(struct mjs* mjs) {
    if(mjs_nargs(mjs) != 1) JS_ERROR_AND_RETURN(mjs, MJS_BAD_ARGS_ERROR, "Pass (pin)");
    uint16_t value = 0;
    if(!js_vgm_gpio_run(mjs, CoprocGpioOpRead, 0, &value)) return;
    mjs_return(mjs, mjs_mk_boolean(mjs, value != 0));
}

// Millivolts, like gpio's readAnalog(). 12-bit ADC, 3.3 V reference.
static void js_vgm_gpio_adc(struct mjs* mjs) {
    if(mjs_nargs(mjs) != 1) JS_ERROR_AND_RETURN(mjs, MJS_BAD_ARGS_ERROR, "Pass (pin)");
    uint16_t value = 0;
    if(!js_vgm_gpio_run(mjs, CoprocGpioOpAdc, 0, &value)) return;
    const uint32_t mv = (uint32_t)value * 3300UL / 4095UL;
    mjs_return(mjs, mjs_mk_number(mjs, mv));
}

// Several pins with one job. Fills `records` with the pins of arg 0 and sets
// `count`; the caller fills in the rest.
#define JS_VGM_MAX_PINS (11U)

static bool js_vgm_gpio_pins(struct mjs* mjs, uint8_t op, uint8_t* records, size_t* count) {
    mjs_val_t pins = mjs_arg(mjs, 0);
    *count = mjs_is_array(pins) ? mjs_array_length(mjs, pins) : 0;
    if(!*count || *count > JS_VGM_MAX_PINS) {
        JS_ERROR_AND_RETURN_VAL(mjs, MJS_BAD_ARGS_ERROR, false, "pins must be 1 to 11 numbers");
    }
    for(size_t i = 0; i < *count; i++) {
        const int pin = mjs_get_int(mjs, mjs_array_get(mjs, pins, i));
        if(pin < 0 || pin > 255) {
            JS_ERROR_AND_RETURN_VAL(mjs, MJS_BAD_ARGS_ERROR, false, "pin out of range");
        }
        records[i * COPROC_GPIO_RECORD_SIZE] = op;
        records[i * COPROC_GPIO_RECORD_SIZE + 1] = pin;
        records[i * COPROC_GPIO_RECORD_SIZE + 2] = 0;
    }
    return true;
}

static bool
    js_vgm_gpio_run_many(struct mjs* mjs, const uint8_t* records, uint8_t* results, size_t count) {
    JsVgmInst* vgm = JS_GET_CONTEXT(mjs);
    const size_t size = count * COPROC_GPIO_RECORD_SIZE;
    size_t result_size = size;
    if(!coproc_run(
           vgm->coproc,
           CoprocTaskGpio,
           records,
           size,
           results,
           &result_size,
           JS_VGM_GPIO_TIMEOUT_MS,
           NULL) ||
       result_size != size) {
        JS_ERROR_AND_RETURN_VAL(mjs, MJS_INTERNAL_ERROR, false, "no answer from the VGM");
    }
    for(size_t i = 0; i < size; i += COPROC_GPIO_RECORD_SIZE) {
        if(results[i] != CoprocGpioStatusOk) {
            JS_ERROR_AND_RETURN_VAL(
                mjs,
                MJS_BAD_ARGS_ERROR,
                false,
                "GPIO %d: %s",
                records[i + 1],
                js_vgm_gpio_status_name(results[i]));
        }
    }
    return true;
}

static void js_vgm_gpio_read_many(struct mjs* mjs) {
    uint8_t records[JS_VGM_MAX_PINS * COPROC_GPIO_RECORD_SIZE];
    uint8_t results[sizeof(records)];
    size_t count;
    if(!js_vgm_gpio_pins(mjs, CoprocGpioOpRead, records, &count)) return;
    if(!js_vgm_gpio_run_many(mjs, records, results, count)) return;
    mjs_val_t levels = mjs_mk_array(mjs);
    for(size_t i = 0; i < count; i++) {
        mjs_array_push(
            mjs, levels, mjs_mk_boolean(mjs, results[i * COPROC_GPIO_RECORD_SIZE + 1] != 0));
    }
    mjs_return(mjs, levels);
}

static void js_vgm_gpio_write_many(struct mjs* mjs) {
    uint8_t records[JS_VGM_MAX_PINS * COPROC_GPIO_RECORD_SIZE];
    uint8_t results[sizeof(records)];
    size_t count;
    if(!js_vgm_gpio_pins(mjs, CoprocGpioOpWrite, records, &count)) return;
    mjs_val_t levels = mjs_arg(mjs, 1);
    if(!mjs_is_array(levels) || mjs_array_length(mjs, levels) != count) {
        JS_ERROR_AND_RETURN(mjs, MJS_BAD_ARGS_ERROR, "levels must be as many as pins");
    }
    for(size_t i = 0; i < count; i++) {
        records[i * COPROC_GPIO_RECORD_SIZE + 2] =
            mjs_is_truthy(mjs, mjs_array_get(mjs, levels, i));
    }
    if(!js_vgm_gpio_run_many(mjs, records, results, count)) return;
    mjs_return(mjs, MJS_UNDEFINED);
}

// ---- Events: edges, and what the UART receives ----

static void js_vgm_event(const void* message, void* context) {
    const CoprocEvent* event = message;
    JsVgmInst* vgm = context;
    if(event->task_type == CoprocTaskGpio) {
        for(size_t i = 0; i + COPROC_GPIO_EDGE_RECORD_SIZE <= event->data_size;
            i += COPROC_GPIO_EDGE_RECORD_SIZE) {
            furi_message_queue_put(vgm->edges, event->data + i, 0);
        }
    } else if(
        event->task_type == CoprocTaskBus && event->data_size > 2 &&
        event->data[0] == CoprocBusOpUartOpen) {
        furi_stream_buffer_send(vgm->received, event->data + 2, event->data_size - 2, 0);
    }
}

static bool js_vgm_listen(struct mjs* mjs, JsVgmInst* vgm, CoprocTaskType task) {
    if(!vgm->events) {
        vgm->edges = furi_message_queue_alloc(64, COPROC_GPIO_EDGE_RECORD_SIZE);
        vgm->received = furi_stream_buffer_alloc(2048, 1);
        vgm->events = furi_pubsub_subscribe(coproc_get_pubsub(vgm->coproc), js_vgm_event, vgm);
    }
    if(vgm->listening & (1UL << task)) return true;
    if(!coproc_events_enable(vgm->coproc, task, true)) {
        coproc_events_enable(vgm->coproc, task, false);
        JS_ERROR_AND_RETURN_VAL(
            mjs, MJS_INTERNAL_ERROR, false, "no events, Flipware VGM firmware 1.0 needed");
    }
    vgm->listening |= 1UL << task;
    return true;
}

static void js_vgm_gpio_watch(struct mjs* mjs) {
    static const JsValueEnumVariant edge_variants[] = {
        {"none", 0},
        {"rise", CoprocGpioEdgeRise},
        {"fall", CoprocGpioEdgeFall},
        {"both", CoprocGpioEdgeRise | CoprocGpioEdgeFall},
    };
    static const JsValueDeclaration arg_list[] = {
        JS_VALUE_SIMPLE(JsValueTypeInt32),
        JS_VALUE_ENUM_W_DEFAULT(uint8_t, edge_variants, CoprocGpioEdgeRise | CoprocGpioEdgeFall),
    };
    static const JsValueArguments args = JS_VALUE_ARGS(arg_list);
    int32_t pin;
    uint8_t edges;
    JS_VALUE_PARSE_ARGS_OR_RETURN(mjs, &args, &pin, &edges);

    JsVgmInst* vgm = JS_GET_CONTEXT(mjs);
    if(edges && !js_vgm_listen(mjs, vgm, CoprocTaskGpio)) return;
    if(!js_vgm_gpio_run(mjs, CoprocGpioOpEdge, edges, NULL)) return;
    mjs_return(mjs, MJS_UNDEFINED);
}

static const JsValueDeclaration js_vgm_timeout_arg_list[] = {
    JS_VALUE_SIMPLE_W_DEFAULT(JsValueTypeInt32, int32_val, INT32_MAX),
};
static const JsValueArguments js_vgm_timeout_args = JS_VALUE_ARGS(js_vgm_timeout_arg_list);

// For waiting in steps, so that the script can be stopped meanwhile. Gives the
// length of the next step; false when the time is over.
#define JS_VGM_WAIT_STEP_MS (50UL)

static bool js_vgm_wait_step(struct mjs* mjs, uint32_t start, uint32_t timeout, uint32_t* step) {
    if(js_flags_wait(mjs, ThreadEventStop, 0) & ThreadEventStop) return false;
    const uint32_t passed = furi_get_tick() - start;
    if(passed >= timeout) return false;
    *step = MIN(timeout - passed, JS_VGM_WAIT_STEP_MS);
    return true;
}

static void js_vgm_gpio_next_edge(struct mjs* mjs) {
    int32_t timeout;
    JS_VALUE_PARSE_ARGS_OR_RETURN(mjs, &js_vgm_timeout_args, &timeout);
    JsVgmInst* vgm = JS_GET_CONTEXT(mjs);
    if(!vgm->edges) {
        JS_ERROR_AND_RETURN(mjs, MJS_BAD_ARGS_ERROR, "call gpioWatch(pin) first");
    }

    uint8_t edge[COPROC_GPIO_EDGE_RECORD_SIZE];
    const uint32_t start = furi_get_tick();
    uint32_t step = 0;
    bool found = false;
    do {
        found = furi_message_queue_get(vgm->edges, edge, step) == FuriStatusOk &&
                edge[0] != COPROC_GPIO_EDGE_LOST;
    } while(!found && js_vgm_wait_step(mjs, start, timeout, &step));

    mjs_val_t result = MJS_UNDEFINED;
    if(found) {
        uint32_t time;
        memcpy(&time, &edge[2], sizeof(time));
        result = mjs_mk_object(mjs);
        JS_ASSIGN_MULTI(mjs, result) {
            JS_FIELD("pin", mjs_mk_number(mjs, edge[0]));
            JS_FIELD("level", mjs_mk_boolean(mjs, edge[1] != 0));
            JS_FIELD("time", mjs_mk_number(mjs, time));
        }
    }
    mjs_return(mjs, result);
}

// ---- PWM and buses ----

// Sets a JS error and returns false unless the status is good
static bool js_vgm_bus_ok(struct mjs* mjs, CoprocBusStatus status) {
    if(status == CoprocBusStatusOk) return true;
    JS_ERROR_AND_RETURN_VAL(
        mjs, MJS_INTERNAL_ERROR, false, "VGM: %s", coproc_bus_status_text(status));
}

static void js_vgm_use_pin(JsVgmInst* vgm, uint8_t pin) {
    if(pin < 32) vgm->used_pins |= 1UL << pin;
}

static uint8_t js_vgm_pin(int32_t pin) {
    // Out of range and "none" are both 0xFF; the module refuses it where it
    // needs a pin
    return pin < 0 || pin > 0xFF ? COPROC_BUS_PIN_NONE : (uint8_t)pin;
}

static void js_vgm_pwm(struct mjs* mjs) {
    static const JsValueDeclaration arg_list[] = {
        JS_VALUE_SIMPLE(JsValueTypeInt32),
        JS_VALUE_SIMPLE(JsValueTypeInt32),
        JS_VALUE_SIMPLE(JsValueTypeDouble),
    };
    static const JsValueArguments args = JS_VALUE_ARGS(arg_list);
    int32_t pin, hz;
    double duty;
    JS_VALUE_PARSE_ARGS_OR_RETURN(mjs, &args, &pin, &hz, &duty);
    if(hz <= 0 || !(duty >= (double)0 && duty <= (double)100)) {
        JS_ERROR_AND_RETURN(
            mjs, MJS_BAD_ARGS_ERROR, "frequency must be over 0, duty from 0 to 100");
    }

    JsVgmInst* vgm = JS_GET_CONTEXT(mjs);
    uint32_t actual;
    const uint16_t hundredths = (uint16_t)(duty * (double)100 + (double)0.5);
    if(!js_vgm_bus_ok(mjs, coproc_bus_pwm(vgm->coproc, js_vgm_pin(pin), hz, hundredths, &actual))) {
        return;
    }
    js_vgm_use_pin(vgm, pin);
    mjs_return(mjs, mjs_mk_number(mjs, actual));
}

static void js_vgm_release(struct mjs* mjs) {
    static const JsValueDeclaration arg_list[] = {JS_VALUE_SIMPLE(JsValueTypeInt32)};
    static const JsValueArguments args = JS_VALUE_ARGS(arg_list);
    int32_t pin;
    JS_VALUE_PARSE_ARGS_OR_RETURN(mjs, &args, &pin);
    JsVgmInst* vgm = JS_GET_CONTEXT(mjs);
    if(!js_vgm_bus_ok(mjs, coproc_bus_release(vgm->coproc, js_vgm_pin(pin)))) return;
    mjs_return(mjs, MJS_UNDEFINED);
}

static mjs_val_t js_vgm_bus_object(struct mjs* mjs, JsVgmBus* bus, uint32_t speed) {
    mjs_val_t object = mjs_mk_object(mjs);
    JS_ASSIGN_MULTI(mjs, object) {
        JS_FIELD(INST_PROP_NAME, mjs_mk_foreign(mjs, bus));
        JS_FIELD("speed", mjs_mk_number(mjs, speed));
    }
    return object;
}

// What an I2C transfer gives: not answering is not an error, as in `i2c`
static bool js_vgm_i2c_answered(struct mjs* mjs, CoprocBusStatus status, bool* answered) {
    *answered = status == CoprocBusStatusOk;
    if(status == CoprocBusStatusNoAck || status == CoprocBusStatusTimeout) return true;
    return js_vgm_bus_ok(mjs, status);
}

#define JS_VGM_I2C_TIMEOUT_MS (100UL)

static bool js_vgm_arg_address(struct mjs* mjs, uint8_t* address) {
    const int value = mjs_get_int(mjs, mjs_arg(mjs, 0));
    if(!mjs_is_number(mjs_arg(mjs, 0)) || value < 0 || value > 0x7F) {
        js_ret_bad_args(mjs, "Address must be a 7-bit number");
        return false;
    }
    *address = value;
    return true;
}

static bool js_vgm_arg_length(struct mjs* mjs, size_t index, size_t* length) {
    if(!js_bus_parse_rx_len(mjs, index, length)) return false;
    if(*length > COPROC_BUS_MAX_TRANSFER) {
        js_ret_bad_args(mjs, "Length must be 1 to 4000");
        return false;
    }
    return true;
}

static void js_vgm_i2c_scan(struct mjs* mjs) {
    JsVgmBus* bus = JS_GET_CONTEXT(mjs);
    uint8_t found[112];
    size_t count = sizeof(found);
    if(!js_vgm_bus_ok(mjs, coproc_bus_i2c_scan(bus->vgm->coproc, bus->id, found, &count))) {
        return;
    }
    mjs_val_t result = mjs_mk_array(mjs);
    for(size_t i = 0; i < count; i++) {
        mjs_array_push(mjs, result, mjs_mk_number(mjs, found[i]));
    }
    mjs_return(mjs, result);
}

static void js_vgm_i2c_is_device_ready(struct mjs* mjs) {
    JsVgmBus* bus = JS_GET_CONTEXT(mjs);
    uint8_t address, byte;
    uint32_t timeout;
    if(!js_bus_check_arg_count_range(mjs, 1, 2) || !js_vgm_arg_address(mjs, &address) ||
       !js_bus_parse_optional_timeout(mjs, 1, JS_VGM_I2C_TIMEOUT_MS, &timeout)) {
        return;
    }
    bool answered;
    if(!js_vgm_i2c_answered(
           mjs,
           coproc_bus_i2c_transfer(bus->vgm->coproc, bus->id, address, NULL, 0, &byte, 1, timeout),
           &answered)) {
        return;
    }
    mjs_return(mjs, mjs_mk_boolean(mjs, answered));
}

static void js_vgm_i2c_write(struct mjs* mjs) {
    JsVgmBus* bus = JS_GET_CONTEXT(mjs);
    uint8_t address;
    uint32_t timeout;
    JsBusTxBuf tx;
    if(!js_bus_check_arg_count_range(mjs, 2, 3) || !js_vgm_arg_address(mjs, &address) ||
       !js_bus_parse_optional_timeout(mjs, 2, JS_VGM_I2C_TIMEOUT_MS, &timeout) ||
       !js_bus_parse_tx_buf(mjs, 1, &tx)) {
        return;
    }
    const CoprocBusStatus status = coproc_bus_i2c_transfer(
        bus->vgm->coproc, bus->id, address, tx.data, tx.len, NULL, 0, timeout);
    js_bus_tx_buf_free(&tx);
    bool answered;
    if(!js_vgm_i2c_answered(mjs, status, &answered)) return;
    mjs_return(mjs, mjs_mk_boolean(mjs, answered));
}

// `tx` may be empty. Frees it.
static void js_vgm_i2c_transfer(
    struct mjs* mjs,
    uint8_t address,
    JsBusTxBuf* tx,
    size_t length,
    uint32_t timeout) {
    JsVgmBus* bus = JS_GET_CONTEXT(mjs);
    uint8_t* in = malloc(length);
    const CoprocBusStatus status = coproc_bus_i2c_transfer(
        bus->vgm->coproc, bus->id, address, tx->data, tx->len, in, length, timeout);
    js_bus_tx_buf_free(tx);
    bool answered;
    if(js_vgm_i2c_answered(mjs, status, &answered)) {
        mjs_return(mjs, answered ? mjs_mk_array_buf(mjs, (char*)in, length) : MJS_UNDEFINED);
    }
    free(in);
}

static void js_vgm_i2c_read(struct mjs* mjs) {
    uint8_t address;
    size_t length;
    uint32_t timeout;
    JsBusTxBuf tx = {0};
    if(!js_bus_check_arg_count_range(mjs, 2, 3) || !js_vgm_arg_address(mjs, &address) ||
       !js_vgm_arg_length(mjs, 1, &length) ||
       !js_bus_parse_optional_timeout(mjs, 2, JS_VGM_I2C_TIMEOUT_MS, &timeout)) {
        return;
    }
    js_vgm_i2c_transfer(mjs, address, &tx, length, timeout);
}

static void js_vgm_i2c_write_read(struct mjs* mjs) {
    uint8_t address;
    size_t length;
    uint32_t timeout;
    JsBusTxBuf tx;
    if(!js_bus_check_arg_count_range(mjs, 3, 4) || !js_vgm_arg_address(mjs, &address) ||
       !js_vgm_arg_length(mjs, 2, &length) ||
       !js_bus_parse_optional_timeout(mjs, 3, JS_VGM_I2C_TIMEOUT_MS, &timeout) ||
       !js_bus_parse_tx_buf(mjs, 1, &tx)) {
        return;
    }
    js_vgm_i2c_transfer(mjs, address, &tx, length, timeout);
}

static void js_vgm_i2c(struct mjs* mjs) {
    static const JsValueDeclaration arg_list[] = {
        JS_VALUE_SIMPLE(JsValueTypeInt32),
        JS_VALUE_SIMPLE(JsValueTypeInt32),
        JS_VALUE_SIMPLE_W_DEFAULT(JsValueTypeInt32, int32_val, 100000),
    };
    static const JsValueArguments args = JS_VALUE_ARGS(arg_list);
    int32_t sda, scl, hz;
    JS_VALUE_PARSE_ARGS_OR_RETURN(mjs, &args, &sda, &scl, &hz);

    JsVgmInst* vgm = JS_GET_CONTEXT(mjs);
    uint8_t id;
    uint32_t speed;
    if(!js_vgm_bus_ok(
           mjs,
           coproc_bus_i2c_open(vgm->coproc, js_vgm_pin(sda), js_vgm_pin(scl), hz, &id, &speed))) {
        return;
    }
    js_vgm_use_pin(vgm, sda);
    JsVgmBus* bus = &vgm->i2c[id & 1];
    bus->id = id;
    mjs_val_t object = js_vgm_bus_object(mjs, bus, speed);
    JS_ASSIGN_MULTI(mjs, object) {
        JS_FIELD("scan", MJS_MK_FN(js_vgm_i2c_scan));
        JS_FIELD("isDeviceReady", MJS_MK_FN(js_vgm_i2c_is_device_ready));
        JS_FIELD("write", MJS_MK_FN(js_vgm_i2c_write));
        JS_FIELD("read", MJS_MK_FN(js_vgm_i2c_read));
        JS_FIELD("writeRead", MJS_MK_FN(js_vgm_i2c_write_read));
    }
    mjs_return(mjs, object);
}

// Frees `tx`, which may be empty
static void js_vgm_spi_transfer(struct mjs* mjs, uint8_t flags, JsBusTxBuf* tx, size_t length) {
    JsVgmBus* bus = JS_GET_CONTEXT(mjs);
    const size_t in_size = length + ((flags & COPROC_BUS_SPI_DUPLEX) ? tx->len : 0);
    uint8_t* in = in_size ? malloc(in_size) : NULL;
    const CoprocBusStatus status =
        coproc_bus_spi_transfer(bus->vgm->coproc, flags, tx->data, tx->len, in, length);
    js_bus_tx_buf_free(tx);
    if(js_vgm_bus_ok(mjs, status)) {
        mjs_return(mjs, in ? mjs_mk_array_buf(mjs, (char*)in, in_size) : MJS_UNDEFINED);
    }
    free(in);
}

static void js_vgm_spi_write(struct mjs* mjs) {
    JsBusTxBuf tx;
    if(!js_bus_check_arg_count_range(mjs, 1, 1) || !js_bus_parse_tx_buf(mjs, 0, &tx)) return;
    js_vgm_spi_transfer(mjs, 0, &tx, 0);
}

static void js_vgm_spi_read(struct mjs* mjs) {
    size_t length;
    JsBusTxBuf tx = {0};
    if(!js_bus_check_arg_count_range(mjs, 1, 1) || !js_vgm_arg_length(mjs, 0, &length)) return;
    js_vgm_spi_transfer(mjs, 0, &tx, length);
}

static void js_vgm_spi_write_read(struct mjs* mjs) {
    JsBusTxBuf tx;
    if(!js_bus_check_arg_count_range(mjs, 1, 1) || !js_bus_parse_tx_buf(mjs, 0, &tx)) return;
    js_vgm_spi_transfer(mjs, COPROC_BUS_SPI_DUPLEX, &tx, 0);
}

static void js_vgm_spi_write_then_read(struct mjs* mjs) {
    size_t length;
    JsBusTxBuf tx;
    if(!js_bus_check_arg_count_range(mjs, 2, 2) || !js_vgm_arg_length(mjs, 1, &length) ||
       !js_bus_parse_tx_buf(mjs, 0, &tx)) {
        return;
    }
    js_vgm_spi_transfer(mjs, 0, &tx, length);
}

static void js_vgm_spi(struct mjs* mjs) {
    static const JsValueDeclaration pin = JS_VALUE_SIMPLE(JsValueTypeInt32);
    static const JsValueDeclaration no_pin =
        JS_VALUE_SIMPLE_W_DEFAULT(JsValueTypeInt32, int32_val, -1);
    static const JsValueDeclaration mode_0 =
        JS_VALUE_SIMPLE_W_DEFAULT(JsValueTypeInt32, int32_val, 0);
    static const JsValueDeclaration mhz_1 =
        JS_VALUE_SIMPLE_W_DEFAULT(JsValueTypeInt32, int32_val, 1000000);
    static const JsValueObjectField fields[] = {
        {"sck", &pin},
        {"mosi", &no_pin},
        {"miso", &no_pin},
        {"cs", &no_pin},
        {"mode", &mode_0},
        {"speed", &mhz_1},
    };
    static const JsValueDeclaration arg_list[] = {JS_VALUE_OBJECT(fields)};
    static const JsValueArguments args = JS_VALUE_ARGS(arg_list);
    int32_t sck, mosi, miso, cs, mode, hz;
    JS_VALUE_PARSE_ARGS_OR_RETURN(mjs, &args, &sck, &mosi, &miso, &cs, &mode, &hz);

    JsVgmInst* vgm = JS_GET_CONTEXT(mjs);
    const CoprocBusSpi spi = {
        .sck = js_vgm_pin(sck),
        .mosi = js_vgm_pin(mosi),
        .miso = js_vgm_pin(miso),
        .cs = js_vgm_pin(cs),
        .mode = mode,
        .hz = hz,
    };
    uint32_t speed;
    if(!js_vgm_bus_ok(mjs, coproc_bus_spi_open(vgm->coproc, &spi, &speed))) return;
    js_vgm_use_pin(vgm, spi.sck);
    mjs_val_t object = js_vgm_bus_object(mjs, &vgm->spi, speed);
    JS_ASSIGN_MULTI(mjs, object) {
        JS_FIELD("write", MJS_MK_FN(js_vgm_spi_write));
        JS_FIELD("read", MJS_MK_FN(js_vgm_spi_read));
        JS_FIELD("writeRead", MJS_MK_FN(js_vgm_spi_write_read));
        JS_FIELD("writeThenRead", MJS_MK_FN(js_vgm_spi_write_then_read));
    }
    mjs_return(mjs, object);
}

static void js_vgm_uart_write(struct mjs* mjs) {
    JsVgmBus* bus = JS_GET_CONTEXT(mjs);
    if(!js_bus_check_arg_count_range(mjs, 1, 1)) return;
    JsBusTxBuf tx = {0};
    mjs_val_t data = mjs_arg(mjs, 0);
    if(mjs_is_string(data)) {
        tx.data = (uint8_t*)mjs_get_string(mjs, &data, &tx.len);
    } else if(!js_bus_parse_tx_buf(mjs, 0, &tx)) {
        return;
    }
    const CoprocBusStatus status = coproc_bus_uart_write(bus->vgm->coproc, tx.data, tx.len);
    js_bus_tx_buf_free(&tx);
    if(!js_vgm_bus_ok(mjs, status)) return;
    mjs_return(mjs, MJS_UNDEFINED);
}

static void js_vgm_uart_read_any(struct mjs* mjs) {
    int32_t timeout;
    JS_VALUE_PARSE_ARGS_OR_RETURN(mjs, &js_vgm_timeout_args, &timeout);
    JsVgmBus* bus = JS_GET_CONTEXT(mjs);
    char data[128];
    const uint32_t start = furi_get_tick();
    uint32_t step = 0;
    size_t size;
    do {
        size = furi_stream_buffer_receive(bus->vgm->received, data, sizeof(data), step);
    } while(!size && js_vgm_wait_step(mjs, start, timeout, &step));
    mjs_return(mjs, size ? mjs_mk_string(mjs, data, size, true) : MJS_UNDEFINED);
}

static void js_vgm_uart_read_bytes(struct mjs* mjs) {
    static const JsValueDeclaration arg_list[] = {
        JS_VALUE_SIMPLE(JsValueTypeInt32),
        JS_VALUE_SIMPLE_W_DEFAULT(JsValueTypeInt32, int32_val, INT32_MAX),
    };
    static const JsValueArguments args = JS_VALUE_ARGS(arg_list);
    int32_t length, timeout;
    JS_VALUE_PARSE_ARGS_OR_RETURN(mjs, &args, &length, &timeout);
    if(length < 1 || length > (int32_t)COPROC_BUS_MAX_TRANSFER) {
        JS_ERROR_AND_RETURN(mjs, MJS_BAD_ARGS_ERROR, "Length must be 1 to 4000");
    }
    JsVgmBus* bus = JS_GET_CONTEXT(mjs);
    char* data = malloc(length);
    const uint32_t start = furi_get_tick();
    uint32_t step = 0;
    size_t size = 0;
    do {
        size += furi_stream_buffer_receive(bus->vgm->received, data + size, length - size, step);
    } while(size < (size_t)length && js_vgm_wait_step(mjs, start, timeout, &step));
    mjs_return(mjs, size ? mjs_mk_array_buf(mjs, data, size) : MJS_UNDEFINED);
    free(data);
}

static void js_vgm_uart(struct mjs* mjs) {
    static const JsValueDeclaration arg_list[] = {
        JS_VALUE_SIMPLE(JsValueTypeInt32),
        JS_VALUE_SIMPLE(JsValueTypeInt32),
        JS_VALUE_SIMPLE(JsValueTypeInt32),
    };
    static const JsValueArguments args = JS_VALUE_ARGS(arg_list);
    int32_t tx, rx, baud;
    JS_VALUE_PARSE_ARGS_OR_RETURN(mjs, &args, &tx, &rx, &baud);

    JsVgmInst* vgm = JS_GET_CONTEXT(mjs);
    if(!js_vgm_listen(mjs, vgm, CoprocTaskBus)) return;
    uint32_t speed;
    if(!js_vgm_bus_ok(
           mjs, coproc_bus_uart_open(vgm->coproc, js_vgm_pin(tx), js_vgm_pin(rx), baud, &speed))) {
        return;
    }
    js_vgm_use_pin(vgm, tx);
    js_vgm_use_pin(vgm, rx);
    mjs_val_t object = js_vgm_bus_object(mjs, &vgm->uart, speed);
    JS_ASSIGN_MULTI(mjs, object) {
        JS_FIELD("write", MJS_MK_FN(js_vgm_uart_write));
        JS_FIELD("readAny", MJS_MK_FN(js_vgm_uart_read_any));
        JS_FIELD("readBytes", MJS_MK_FN(js_vgm_uart_read_bytes));
    }
    mjs_return(mjs, object);
}

static void* js_vgm_create(struct mjs* mjs, mjs_val_t* object, JsModules* modules) {
    UNUSED(modules);
    JsVgmInst* vgm = malloc(sizeof(JsVgmInst));
    vgm->i2c[0].vgm = vgm->i2c[1].vgm = vgm->spi.vgm = vgm->uart.vgm = vgm;
    vgm->coproc = furi_record_open(RECORD_COPROC);
    vgm->imu = imu_alloc();
    vgm->present = imu_present(vgm->imu);
    if(!vgm->present) FURI_LOG_W(TAG, "VGM not present.");
    mjs_val_t vgm_obj = mjs_mk_object(mjs);
    mjs_set(mjs, vgm_obj, INST_PROP_NAME, ~0, mjs_mk_foreign(mjs, vgm));
    mjs_set(mjs, vgm_obj, "getPitch", ~0, MJS_MK_FN(js_vgm_get_pitch));
    mjs_set(mjs, vgm_obj, "getRoll", ~0, MJS_MK_FN(js_vgm_get_roll));
    mjs_set(mjs, vgm_obj, "getYaw", ~0, MJS_MK_FN(js_vgm_get_yaw));
    mjs_set(mjs, vgm_obj, "deltaYaw", ~0, MJS_MK_FN(js_vgm_delta_yaw));
    mjs_set(mjs, vgm_obj, "present", ~0, MJS_MK_FN(js_vgm_present));
    mjs_set(mjs, vgm_obj, "gpioMode", ~0, MJS_MK_FN(js_vgm_gpio_mode));
    mjs_set(mjs, vgm_obj, "gpioWrite", ~0, MJS_MK_FN(js_vgm_gpio_write));
    mjs_set(mjs, vgm_obj, "gpioRead", ~0, MJS_MK_FN(js_vgm_gpio_read));
    mjs_set(mjs, vgm_obj, "gpioAdc", ~0, MJS_MK_FN(js_vgm_gpio_adc));
    mjs_set(mjs, vgm_obj, "gpioReadMany", ~0, MJS_MK_FN(js_vgm_gpio_read_many));
    mjs_set(mjs, vgm_obj, "gpioWriteMany", ~0, MJS_MK_FN(js_vgm_gpio_write_many));
    mjs_set(mjs, vgm_obj, "gpioWatch", ~0, MJS_MK_FN(js_vgm_gpio_watch));
    mjs_set(mjs, vgm_obj, "gpioNextEdge", ~0, MJS_MK_FN(js_vgm_gpio_next_edge));
    mjs_set(mjs, vgm_obj, "pwm", ~0, MJS_MK_FN(js_vgm_pwm));
    mjs_set(mjs, vgm_obj, "release", ~0, MJS_MK_FN(js_vgm_release));
    mjs_set(mjs, vgm_obj, "i2c", ~0, MJS_MK_FN(js_vgm_i2c));
    mjs_set(mjs, vgm_obj, "spi", ~0, MJS_MK_FN(js_vgm_spi));
    mjs_set(mjs, vgm_obj, "uart", ~0, MJS_MK_FN(js_vgm_uart));
    *object = vgm_obj;
    return vgm;
}

static void js_vgm_destroy(void* inst) {
    JsVgmInst* vgm = inst;
    furi_assert(vgm);
    // The next script, or the next command, finds the pins free
    for(uint8_t pin = 0; pin < 32; pin++) {
        if(vgm->used_pins & (1UL << pin)) coproc_bus_release(vgm->coproc, pin);
    }
    if(vgm->events) {
        for(size_t task = 0; task < CoprocTaskCount; task++) {
            if(vgm->listening & (1UL << task)) {
                coproc_events_enable(vgm->coproc, (CoprocTaskType)task, false);
            }
        }
        furi_pubsub_unsubscribe(coproc_get_pubsub(vgm->coproc), vgm->events);
        furi_message_queue_free(vgm->edges);
        furi_stream_buffer_free(vgm->received);
    }
    imu_free(vgm->imu);
    vgm->imu = NULL;
    furi_record_close(RECORD_COPROC);
    vgm->coproc = NULL;
    free(vgm);
}

static const JsModuleDescriptor js_vgm_desc = {
    "vgm",
    js_vgm_create,
    js_vgm_destroy,
    NULL,
};

static const FlipperAppPluginDescriptor plugin_descriptor = {
    .appid = PLUGIN_APP_ID,
    .ep_api_version = PLUGIN_API_VERSION,
    .entry_point = &js_vgm_desc,
};

const FlipperAppPluginDescriptor* js_vgm_ep(void) {
    return &plugin_descriptor;
}
