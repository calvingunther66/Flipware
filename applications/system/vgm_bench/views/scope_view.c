#include "scope_view.h"
#include "../helpers/bench_wave.h"

#include <furi.h>
#include <gui/elements.h>
#include <input/input.h>

#define TOP        8
#define HEIGHT     48 // of the picture
#define DIVISION   16
#define REFERENCE  3300 // mV
#define FULL_SCALE 4095
// How far a signal has to go past its middle to count as a crossing
#define HYSTERESIS 40

struct ScopeView {
    View* view;
    ScopeViewCallback callback;
    void* context;
};

static uint32_t to_mv(uint32_t value) {
    return (value * REFERENCE + FULL_SCALE / 2) / FULL_SCALE;
}

static int32_t to_y(const ScopeViewState* state, uint16_t value) {
    const int32_t y = TOP + HEIGHT - 1 - (int32_t)value * (HEIGHT - 1) / state->full;
    return MAX(y, TOP);
}

// Points between two crossings of the middle in the same direction, times 256;
// 0 when there are fewer than two.
static uint32_t find_period(const uint16_t* values, uint16_t low, uint16_t high) {
    if(high - low < 4 * HYSTERESIS) return 0;
    const int32_t middle = (low + high) / 2;
    int32_t first = -1, last = 0;
    uint16_t periods = 0;
    bool below = false;
    for(uint8_t i = 0; i < SCOPE_POINTS; i++) {
        if(values[i] < middle - HYSTERESIS) below = true;
        if(!below || values[i] < middle || i == 0) continue;
        below = false;
        // Between the two points, where the line crosses
        const int32_t rise = values[i] - values[i - 1];
        const int32_t at = i * 256 - (rise > 0 ? (values[i] - middle) * 256 / rise : 0);
        if(first < 0) {
            first = at;
        } else {
            last = at;
            periods++;
        }
    }
    return periods ? (last - first) / periods : 0;
}

static void scope_view_draw(Canvas* canvas, void* context) {
    const ScopeViewState* state = context;
    canvas_clear(canvas);
    canvas_set_font(canvas, FontSecondary);
    if(state->problem) {
        elements_multiline_text_aligned(canvas, 64, 32, AlignCenter, AlignCenter, state->problem);
        return;
    }
    char text[32], line[40];

    for(uint8_t x = 0; x < 128; x += DIVISION) {
        for(uint8_t y = TOP; y < TOP + HEIGHT; y += 8)
            canvas_draw_dot(canvas, x, y);
    }

    if(state->have) {
        for(uint8_t input = 0; input < state->input_count; input++) {
            const uint16_t* values = state->values[input];
            for(uint8_t x = 1; x < SCOPE_POINTS; x++) {
                const int32_t from = to_y(state, values[x - 1]), to = to_y(state, values[x]);
                if(input == 0) {
                    canvas_draw_line(canvas, x - 1, from, x, to);
                } else if(x & 1) {
                    canvas_draw_dot(canvas, x, to); // the second one is dotted
                }
            }
        }
        uint16_t low = UINT16_MAX, high = 0;
        for(uint8_t x = 0; x < SCOPE_POINTS; x++) {
            low = MIN(low, state->values[0][x]);
            high = MAX(high, state->values[0][x]);
        }
        snprintf(line, sizeof(line), "%lu-%lu mV", to_mv(low), to_mv(high));
        canvas_draw_str(canvas, 0, 7, line);
        const uint32_t period = find_period(state->values[0], low, high);
        if(period) {
            // A point is 1/16 of a division.
            const uint64_t hertz =
                1000000ull * 256 * DIVISION / ((uint64_t)period * state->division_us);
            bench_format_rate(text, sizeof(text), hertz);
            canvas_draw_str_aligned(canvas, 127, 7, AlignRight, AlignBottom, text);
        }
    } else {
        canvas_draw_str_aligned(canvas, 64, 32, AlignCenter, AlignCenter, "Sampling...");
    }

    if(state->use_trigger) {
        const int32_t y = to_y(state, state->level);
        canvas_draw_line(canvas, 124, y, 127, y);
        canvas_draw_dot(canvas, 125, y - 1);
        canvas_draw_dot(canvas, 125, y + 1);
    }

    bench_format_time(text, sizeof(text), state->division_us, 1000000);
    snprintf(line, sizeof(line), "%s/div", text);
    canvas_draw_str(canvas, 0, 64, line);
    if(state->use_trigger) {
        snprintf(line, sizeof(line), "%lu mV", to_mv(state->level));
        canvas_draw_str_aligned(canvas, 127, 64, AlignRight, AlignBottom, line);
    }
    const char* mode = state->hold         ? "HOLD" :
                       !state->use_trigger ? "free" :
                       state->triggered    ? "trig" :
                                             "wait";
    canvas_draw_str_aligned(canvas, 68, 64, AlignCenter, AlignBottom, mode);
}

static bool scope_view_input(InputEvent* event, void* context) {
    ScopeView* scope = context;
    if(event->key == InputKeyBack || !scope->callback) return false;
    ScopeViewEvent what;
    if(event->key == InputKeyOk) {
        if(event->type == InputTypeShort) {
            what = ScopeViewHold;
        } else if(event->type == InputTypeLong) {
            what = ScopeViewSettings;
        } else {
            return false;
        }
    } else {
        if(event->type != InputTypeShort && event->type != InputTypeRepeat) return false;
        what = event->key == InputKeyLeft  ? ScopeViewFaster :
               event->key == InputKeyRight ? ScopeViewSlower :
               event->key == InputKeyUp    ? ScopeViewLevelUp :
                                             ScopeViewLevelDown;
    }
    scope->callback(scope->context, what);
    return true;
}

ScopeView* scope_view_alloc(void) {
    ScopeView* scope = malloc(sizeof(ScopeView));
    scope->view = view_alloc();
    view_allocate_model(scope->view, ViewModelTypeLocking, sizeof(ScopeViewState));
    with_view_model(
        scope->view,
        ScopeViewState * model,
        {
            model->full = FULL_SCALE;
            model->division_us = 1000;
        },
        false);
    view_set_context(scope->view, scope);
    view_set_draw_callback(scope->view, scope_view_draw);
    view_set_input_callback(scope->view, scope_view_input);
    return scope;
}

void scope_view_free(ScopeView* scope) {
    view_free(scope->view);
    free(scope);
}

View* scope_view_get_view(ScopeView* scope) {
    return scope->view;
}

void scope_view_set_callback(ScopeView* scope, ScopeViewCallback callback, void* context) {
    scope->callback = callback;
    scope->context = context;
}

void scope_view_set(ScopeView* scope, const ScopeViewState* state) {
    with_view_model(scope->view, ScopeViewState * model, { *model = *state; }, true);
}
