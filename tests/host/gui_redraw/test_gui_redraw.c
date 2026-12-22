#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <furi.h>
#include <gui/canvas.h>
#include <gui/elements.h>
#include <gui/view.h>
#include <gui/view_i.h>
#include <gui/modules/variable_item_list.h>
#include "applications/services/gui/modules/widget.h"
#include <momentum/settings.h>
#include <assets_icons.h>

/* ---------------- Minimal stubs for production GUI modules ---------------- */

MomentumSettings momentum_settings = {0};

const Icon I_Lock_7x8 = {.width = 7, .height = 8};
const Icon I_WarningDolphin_45x42 = {.width = 45, .height = 42};

struct FuriMutex {
    int locked;
};

struct FuriTimer {
    int dummy;
};

FuriMutex* furi_mutex_alloc(FuriMutexType type) {
    (void)type;
    return calloc(1, sizeof(FuriMutex));
}

void furi_mutex_free(FuriMutex* instance) {
    free(instance);
}

FuriStatus furi_mutex_acquire(FuriMutex* instance, uint32_t timeout) {
    (void)timeout;
    assert(instance != NULL);
    instance->locked++;
    return FuriStatusOk;
}

FuriStatus furi_mutex_release(FuriMutex* instance) {
    assert(instance != NULL);
    assert(instance->locked > 0);
    instance->locked--;
    return FuriStatusOk;
}

FuriTimer* furi_timer_alloc(FuriTimerCallback func, FuriTimerType type, void* context) {
    (void)func;
    (void)type;
    (void)context;
    return calloc(1, sizeof(FuriTimer));
}

void furi_timer_free(FuriTimer* instance) {
    free(instance);
}

FuriStatus furi_timer_start(FuriTimer* instance, uint32_t ticks) {
    (void)instance;
    (void)ticks;
    return FuriStatusOk;
}

FuriStatus furi_timer_stop(FuriTimer* instance) {
    (void)instance;
    return FuriStatusOk;
}

uint32_t furi_kernel_get_tick_frequency(void) {
    return 1000;
}

/* Canvas & elements stubs (draw paths are not exercised directly here) */
size_t canvas_width(const Canvas* canvas) {
    (void)canvas;
    return 128;
}
void canvas_clear(Canvas* canvas) {
    (void)canvas;
}
void canvas_set_font(Canvas* canvas, Font font) {
    (void)canvas;
    (void)font;
}
void canvas_set_color(Canvas* canvas, Color color) {
    (void)canvas;
    (void)color;
}
void canvas_draw_str(Canvas* canvas, int32_t x, int32_t y, const char* str) {
    (void)canvas;
    (void)x;
    (void)y;
    (void)str;
}
void canvas_draw_str_aligned(
    Canvas* canvas,
    int32_t x,
    int32_t y,
    Align horizontal,
    Align vertical,
    const char* str) {
    (void)canvas;
    (void)x;
    (void)y;
    (void)horizontal;
    (void)vertical;
    (void)str;
}
void canvas_draw_icon(Canvas* canvas, int32_t x, int32_t y, const Icon* icon) {
    (void)canvas;
    (void)x;
    (void)y;
    (void)icon;
}
void canvas_draw_box(Canvas* canvas, int32_t x, int32_t y, size_t width, size_t height) {
    (void)canvas;
    (void)x;
    (void)y;
    (void)width;
    (void)height;
}
void canvas_draw_rframe(
    Canvas* canvas,
    int32_t x,
    int32_t y,
    size_t width,
    size_t height,
    size_t radius) {
    (void)canvas;
    (void)x;
    (void)y;
    (void)width;
    (void)height;
    (void)radius;
}
void canvas_draw_frame(Canvas* canvas, int32_t x, int32_t y, size_t width, size_t height) {
    (void)canvas;
    (void)x;
    (void)y;
    (void)width;
    (void)height;
}
void canvas_draw_overlay(Canvas* canvas) {
    (void)canvas;
}
void canvas_reset_scroll_overflow(Canvas* canvas) {
    (void)canvas;
}
bool canvas_has_scroll_overflow(const Canvas* canvas) {
    (void)canvas;
    return false;
}
uint16_t canvas_string_width(Canvas* canvas, const char* str) {
    (void)canvas;
    uint16_t n = 0;
    while(str && str[n])
        n++;
    return (uint16_t)(n * 6);
}
size_t canvas_current_font_height(const Canvas* canvas) {
    (void)canvas;
    return 10;
}
const CanvasFontParameters* canvas_get_font_params(const Canvas* canvas, Font font) {
    (void)canvas;
    (void)font;
    static const CanvasFontParameters params = {
        .leading_default = 10,
        .leading_min = 8,
        .height = 8,
        .descender = 2,
    };
    return &params;
}
size_t canvas_glyph_width(Canvas* canvas, uint16_t symbol) {
    (void)canvas;
    (void)symbol;
    return 6;
}
void elements_slightly_rounded_box(
    Canvas* canvas,
    int32_t x,
    int32_t y,
    size_t width,
    size_t height) {
    (void)canvas;
    (void)x;
    (void)y;
    (void)width;
    (void)height;
}
void elements_scrollable_text_line(
    Canvas* canvas,
    int32_t x,
    int32_t y,
    size_t width,
    FuriString* string,
    size_t scroll,
    bool ellipsis) {
    (void)canvas;
    (void)x;
    (void)y;
    (void)width;
    (void)string;
    (void)scroll;
    (void)ellipsis;
}
void elements_scrollable_text_line_centered(
    Canvas* canvas,
    int32_t x,
    int32_t y,
    size_t width,
    FuriString* string,
    size_t scroll,
    bool ellipsis,
    bool centered) {
    (void)canvas;
    (void)x;
    (void)y;
    (void)width;
    (void)string;
    (void)scroll;
    (void)ellipsis;
    (void)centered;
}
void elements_scrollbar(Canvas* canvas, size_t pos, size_t total) {
    (void)canvas;
    (void)pos;
    (void)total;
}
void elements_scrollbar_pos(
    Canvas* canvas,
    int32_t x,
    int32_t y,
    size_t height,
    size_t pos,
    size_t total) {
    (void)canvas;
    (void)x;
    (void)y;
    (void)height;
    (void)pos;
    (void)total;
}
void elements_multiline_text_aligned(
    Canvas* canvas,
    int32_t x,
    int32_t y,
    Align horizontal,
    Align vertical,
    const char* text) {
    (void)canvas;
    (void)x;
    (void)y;
    (void)horizontal;
    (void)vertical;
    (void)text;
}
void elements_button_left(Canvas* canvas, const char* str) {
    (void)canvas;
    (void)str;
}
void elements_button_right(Canvas* canvas, const char* str) {
    (void)canvas;
    (void)str;
}
void elements_button_center(Canvas* canvas, const char* str) {
    (void)canvas;
    (void)str;
}

/* ---------------- Test helpers ---------------- */

typedef struct {
    uint32_t updates;
    uint32_t button_calls;
    GuiButtonType last_button;
    InputType last_input_type;
} CounterState;

static void count_updates(View* view, void* context) {
    (void)view;
    CounterState* state = context;
    state->updates++;
}

static void on_button(GuiButtonType result, InputType type, void* context) {
    CounterState* state = context;
    state->button_calls++;
    state->last_button = result;
    state->last_input_type = type;
}

/* ---------------- Test cases ---------------- */

static void test_variable_item_list_get_zero_redraws(void) {
    CounterState state = {0};
    VariableItemList* list = variable_item_list_alloc();
    View* view = variable_item_list_get_view(list);

    view_set_update_callback(view, count_updates);
    view_set_update_callback_context(view, &state);

    VariableItem* items[5];
    for(uint8_t i = 0; i < 5; i++) {
        items[i] = variable_item_list_add(list, "Row", 2, NULL, NULL);
    }
    assert(state.updates == 5);
    state.updates = 0;

    // Simulate a refresh loop reading every item + out-of-range lookup.
    for(uint8_t i = 0; i < 5; i++) {
        VariableItem* got = variable_item_list_get(list, i);
        assert(got == items[i]);
        variable_item_set_current_value_index(got, 1);
        variable_item_set_current_value_text(got, "ON");
    }
    assert(variable_item_list_get(list, 5) == NULL);
    assert(state.updates == 0);

    // Setting header after the loop commits exactly once (subghz_scene_plugins pattern).
    variable_item_list_set_header(list, "Header");
    assert(state.updates == 1);

    // Explicit with_view_model commit after mutations commits exactly once (custom-event pattern).
    state.updates = 0;
    VariableItem* got = variable_item_list_get(list, 0);
    variable_item_set_locked(got, true, "Locked");
    assert(state.updates == 0);
    with_view_model(view, void* model, { UNUSED(model); }, true);
    assert(state.updates == 1);

    variable_item_list_free(list);
}

static void test_widget_input_redraw_gating(void) {
    CounterState state = {0};
    Widget* widget = widget_alloc();
    View* view = widget_get_view(widget);

    widget_add_string_element(widget, 64, 10, AlignCenter, AlignTop, FontPrimary, "Hello");
    widget_add_button_element(widget, GuiButtonTypeLeft, "Back", on_button, &state);
    widget_add_button_element(widget, GuiButtonTypeRight, "Next", on_button, &state);

    view_set_update_callback(view, count_updates);
    view_set_update_callback_context(view, &state);

    // Unhandled keys across press/short/release/repeat must emit zero redraws.
    const InputKey unhandled_keys[] = {InputKeyUp, InputKeyDown, InputKeyOk, InputKeyBack};
    const InputType types[] = {InputTypePress, InputTypeShort, InputTypeRelease, InputTypeRepeat};
    for(size_t k = 0; k < sizeof(unhandled_keys) / sizeof(unhandled_keys[0]); k++) {
        for(size_t t = 0; t < sizeof(types) / sizeof(types[0]); t++) {
            InputEvent ev = {.key = unhandled_keys[k], .type = types[t]};
            bool consumed = view_input(view, &ev);
            assert(!consumed);
        }
    }
    assert(state.updates == 0);
    assert(state.button_calls == 0);

    // Handled Left button emits 1 redraw and invokes callback.
    InputEvent left_short = {.key = InputKeyLeft, .type = InputTypeShort};
    assert(view_input(view, &left_short));
    assert(state.updates == 1);
    assert(state.button_calls == 1);
    assert(state.last_button == GuiButtonTypeLeft);

    // Handled Right button emits 1 redraw and invokes callback.
    InputEvent right_short = {.key = InputKeyRight, .type = InputTypeShort};
    assert(view_input(view, &right_short));
    assert(state.updates == 2);
    assert(state.button_calls == 2);
    assert(state.last_button == GuiButtonTypeRight);

    widget_free(widget);
}

static void test_widget_text_scroll_input_gating(void) {
    CounterState state = {0};
    Widget* widget = widget_alloc();
    View* view = widget_get_view(widget);

    widget_add_text_scroll_element(
        widget, 0, 0, 128, 30, "Line 1\nLine 2\nLine 3\nLine 4\nLine 5\nLine 6\nLine 7\nLine 8");

    // Draw once so text_scroll computes its wrapped lines and max scroll offset.
    int dummy_canvas = 0;
    view_draw(view, (Canvas*)&dummy_canvas);

    view_set_update_callback(view, count_updates);
    view_set_update_callback_context(view, &state);

    // Unhandled key (Left/Right/Ok) must emit zero updates.
    InputEvent ev_left = {.key = InputKeyLeft, .type = InputTypeShort};
    assert(!view_input(view, &ev_left));
    assert(state.updates == 0);

    // Press/Release on Down is ignored by text_scroll (only Short/Repeat scroll).
    InputEvent ev_down_press = {.key = InputKeyDown, .type = InputTypePress};
    assert(!view_input(view, &ev_down_press));
    assert(state.updates == 0);

    // Scrolling down consumes the event and emits exactly one update.
    InputEvent ev_down_short = {.key = InputKeyDown, .type = InputTypeShort};
    assert(view_input(view, &ev_down_short));
    assert(state.updates == 1);

    // Scrolling back up consumes the event and emits one more update.
    InputEvent ev_up_short = {.key = InputKeyUp, .type = InputTypeShort};
    assert(view_input(view, &ev_up_short));
    assert(state.updates == 2);

    widget_free(widget);
}

int main(void) {
    test_variable_item_list_get_zero_redraws();
    test_widget_input_redraw_gating();
    test_widget_text_scroll_input_gating();
    printf("gui_redraw: all tests passed\n");
    return 0;
}
