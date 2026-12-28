#include "gpio_vgm_pins.h"

#include <furi.h>
#include <gui/elements.h>

// The pins of the Video Game Module's breakout, all of them on one screen

static const uint8_t vgm_pins[] = {16, 17, 21, 22, 23, 24, 25, 26, 27, 28, 29};
#define VGM_PIN_COUNT COUNT_OF(vgm_pins)

static const char* const vgm_modes[] = {
    [CoprocGpioModeInput] = "Input",
    [CoprocGpioModeOutput] = "Output",
    [CoprocGpioModePullUp] = "Pull-up",
    [CoprocGpioModePullDown] = "Pull-down",
};

struct GpioVgmPins {
    View* view;
};

typedef struct {
    uint8_t selected;
    uint8_t mode[VGM_PIN_COUNT]; // CoprocGpioMode
    bool drive[VGM_PIN_COUNT]; // What an output is set to
    bool level[VGM_PIN_COUNT]; // What was read
    uint16_t changed; // Pins whose mode or level isn't sent yet, as bits
    bool connected;
} GpioVgmPinsModel;

static void gpio_vgm_pins_draw_callback(Canvas* canvas, void* _model) {
    const GpioVgmPinsModel* model = _model;
    canvas_set_font(canvas, FontPrimary);
    if(!model->connected) {
        canvas_draw_str_aligned(canvas, 64, 20, AlignCenter, AlignTop, "No answer");
        canvas_set_font(canvas, FontSecondary);
        canvas_draw_str_aligned(
            canvas, 64, 34, AlignCenter, AlignTop, "from the Video Game Module");
        return;
    }

    char text[24];
    const uint8_t selected = model->selected;
    snprintf(text, sizeof(text), "GPIO %u", vgm_pins[selected]);
    canvas_draw_str_aligned(canvas, 126, 10, AlignRight, AlignBottom, text);

    canvas_set_font(canvas, FontKeyboard);
    for(size_t i = 0; i < VGM_PIN_COUNT; i++) {
        const int32_t x = 3 + i * 11;
        // Two digits, one above the other: eleven numbers don't fit side by side
        snprintf(text, sizeof(text), "%u", vgm_pins[i] / 10);
        canvas_draw_str(canvas, x + 2, 23, text);
        snprintf(text, sizeof(text), "%u", vgm_pins[i] % 10);
        canvas_draw_str(canvas, x + 2, 31, text);
        if(model->level[i]) {
            canvas_draw_box(canvas, x + 1, 34, 8, 8);
        } else {
            canvas_draw_frame(canvas, x + 1, 34, 8, 8);
        }
        if(i == selected) canvas_draw_rframe(canvas, x - 1, 13, 12, 31, 2);
    }

    canvas_set_font(canvas, FontSecondary);
    elements_button_up(canvas, vgm_modes[model->mode[selected]]);
    canvas_draw_str_aligned(
        canvas, 126, 61, AlignRight, AlignBottom, model->level[selected] ? "High" : "Low");
    if(model->mode[selected] == CoprocGpioModeOutput) {
        elements_button_center(canvas, model->drive[selected] ? "Set low" : "Set high");
    }
}

static bool gpio_vgm_pins_input_callback(InputEvent* event, void* context) {
    GpioVgmPins* instance = context;
    if(event->type != InputTypeShort && event->type != InputTypeRepeat) return false;
    if(event->key == InputKeyBack) return false;

    with_view_model(
        instance->view,
        GpioVgmPinsModel * model,
        {
            const uint8_t selected = model->selected;
            uint8_t* mode = &model->mode[selected];
            if(event->key == InputKeyLeft) {
                model->selected = (selected + VGM_PIN_COUNT - 1) % VGM_PIN_COUNT;
            } else if(event->key == InputKeyRight) {
                model->selected = (selected + 1) % VGM_PIN_COUNT;
            } else if(event->key == InputKeyOk) {
                if(*mode == CoprocGpioModeOutput) {
                    model->drive[selected] = !model->drive[selected];
                    model->changed |= 1U << selected;
                }
            } else {
                const size_t count = COUNT_OF(vgm_modes);
                *mode = (*mode + (event->key == InputKeyUp ? 1 : count - 1)) % count;
                model->drive[selected] = false;
                model->changed |= 1U << selected;
            }
        },
        true);
    return true;
}

GpioVgmPins* gpio_vgm_pins_alloc(void) {
    GpioVgmPins* instance = malloc(sizeof(GpioVgmPins));
    instance->view = view_alloc();
    view_allocate_model(instance->view, ViewModelTypeLocking, sizeof(GpioVgmPinsModel));
    view_set_context(instance->view, instance);
    view_set_draw_callback(instance->view, gpio_vgm_pins_draw_callback);
    view_set_input_callback(instance->view, gpio_vgm_pins_input_callback);
    return instance;
}

void gpio_vgm_pins_free(GpioVgmPins* instance) {
    furi_assert(instance);
    view_free(instance->view);
    free(instance);
}

View* gpio_vgm_pins_get_view(GpioVgmPins* instance) {
    furi_assert(instance);
    return instance->view;
}

// The results take the records' place
static bool gpio_vgm_pins_run(Coproc* coproc, uint8_t* records, size_t count) {
    uint8_t results[3 * VGM_PIN_COUNT * COPROC_GPIO_RECORD_SIZE];
    const size_t size = count * COPROC_GPIO_RECORD_SIZE;
    size_t result_size = size;
    if(!coproc_supports(coproc, CoprocTaskGpio) ||
       !coproc_run(coproc, CoprocTaskGpio, records, size, results, &result_size, 300, NULL) ||
       result_size != size) {
        return false;
    }
    memcpy(records, results, size);
    return true;
}

static size_t
    gpio_vgm_pins_add(uint8_t* records, size_t count, uint8_t op, size_t i, uint8_t arg) {
    uint8_t* record = records + count * COPROC_GPIO_RECORD_SIZE;
    record[0] = op;
    record[1] = vgm_pins[i];
    record[2] = arg;
    return count + 1;
}

void gpio_vgm_pins_reset(GpioVgmPins* instance, Coproc* coproc) {
    furi_assert(instance);
    uint8_t records[VGM_PIN_COUNT * COPROC_GPIO_RECORD_SIZE];
    size_t count = 0;
    with_view_model(
        instance->view,
        GpioVgmPinsModel * model,
        {
            for(size_t i = 0; i < VGM_PIN_COUNT; i++) {
                // Not the pins that nobody touched: the module can have its
                // LED or a bus on them
                if(model->mode[i] != CoprocGpioModeInput) {
                    count = gpio_vgm_pins_add(
                        records, count, CoprocGpioOpMode, i, CoprocGpioModeInput);
                }
                model->mode[i] = CoprocGpioModeInput;
                model->drive[i] = false;
            }
            model->changed = 0;
        },
        true);
    if(count) gpio_vgm_pins_run(coproc, records, count);
}

void gpio_vgm_pins_update(GpioVgmPins* instance, Coproc* coproc) {
    furi_assert(instance);
    // Mode and level for each, then a read of all
    uint8_t records[3 * VGM_PIN_COUNT * COPROC_GPIO_RECORD_SIZE];
    size_t count = 0;
    uint16_t changed = 0;
    with_view_model(
        instance->view,
        GpioVgmPinsModel * model,
        {
            changed = model->changed;
            model->changed = 0;
            for(size_t i = 0; i < VGM_PIN_COUNT; i++) {
                if(!(changed & (1U << i))) continue;
                count = gpio_vgm_pins_add(records, count, CoprocGpioOpMode, i, model->mode[i]);
                if(model->mode[i] == CoprocGpioModeOutput) {
                    count =
                        gpio_vgm_pins_add(records, count, CoprocGpioOpWrite, i, model->drive[i]);
                }
            }
        },
        false);
    const size_t first_read = count;
    for(size_t i = 0; i < VGM_PIN_COUNT; i++) {
        count = gpio_vgm_pins_add(records, count, CoprocGpioOpRead, i, 0);
    }

    const bool connected = gpio_vgm_pins_run(coproc, records, count);
    with_view_model(
        instance->view,
        GpioVgmPinsModel * model,
        {
            // Lost: they are sent again when the module is back
            if(!connected) model->changed |= changed;
            model->connected = connected;
            for(size_t i = 0; connected && i < VGM_PIN_COUNT; i++) {
                model->level[i] = records[(first_read + i) * COPROC_GPIO_RECORD_SIZE + 1];
            }
        },
        true);
}
