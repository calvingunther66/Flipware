#include "wave_view.h"
#include "../helpers/bench_pins.h"
#include "../helpers/bench_wave.h"

#include <furi.h>
#include <gui/elements.h>
#include <input/input.h>

#define TOP        9 // below the numbers
#define BOTTOM     55 // above the decoder's line
#define MIDDLE     64
#define ROW_MIN    9
#define ROW_MAX    15
#define LABEL_SIZE 12

struct WaveView {
    View* view;
    WaveViewCallback callback;
    void* context;
};

typedef struct {
    const BenchCapture* capture;
    const BenchDecoded* decoded;
    uint32_t cursor; // the sample in the middle
    int8_t zoom;
    uint8_t channels[BENCH_CHANNELS]; // that were captured
    uint8_t channel_count;
    uint8_t selected; // index of these
    uint8_t first; // the one in the top row
    bool marked;
    uint32_t mark;
    BenchWave wave;
} WaveModel;

static uint8_t row_height(const WaveModel* model) {
    if(!model->channel_count) return ROW_MAX;
    const uint8_t height = (BOTTOM - TOP) / model->channel_count;
    return CLAMP(height, ROW_MAX, ROW_MIN);
}

static uint8_t rows_shown(const WaveModel* model) {
    return MIN((BOTTOM - TOP) / row_height(model), model->channel_count);
}

static int64_t left_edge(const WaveModel* model) {
    return (int64_t)model->cursor - bench_wave_samples(MIDDLE, model->zoom);
}

static int32_t to_x(const WaveModel* model, uint32_t sample) {
    const int64_t apart = (int64_t)sample - left_edge(model);
    const int64_t x = model->zoom >= 0 ? apart >> model->zoom : apart * (1 << -model->zoom);
    return CLAMP(x, 1000, -1000);
}

static void draw_channel(Canvas* canvas, const WaveModel* model, uint8_t channel, int32_t top) {
    const uint8_t height = row_height(model) - 3;
    const uint16_t bit = 1u << channel;
    const int32_t bottom = top + height;
    bool last = false, drawn = false;
    for(int32_t x = 0; x < BENCH_WAVE_WIDTH; x++) {
        const bool high = model->wave.high[x] & bit;
        const bool low = model->wave.low[x] & bit;
        if(!high && !low) {
            drawn = false;
        } else if((high && low) || (drawn && last != high)) {
            canvas_draw_line(canvas, x, top, x, bottom);
            drawn = true;
            // The level that goes on from here shows in the next pixel.
            last = high && low ? (x + 1 < BENCH_WAVE_WIDTH && (model->wave.high[x + 1] & bit)) :
                                 high;
        } else {
            canvas_draw_dot(canvas, x, high ? top : bottom);
            last = high;
            drawn = true;
        }
    }
}

static void draw_notes(Canvas* canvas, const WaveModel* model) {
    const BenchDecoded* decoded = model->decoded;
    // The first one that ends right of the left edge
    const int64_t left = left_edge(model);
    uint16_t low = 0, high = decoded->count;
    while(low < high) {
        const uint16_t middle = (low + high) / 2;
        if((int64_t)decoded->notes[middle].end < left) {
            low = middle + 1;
        } else {
            high = middle;
        }
    }
    int32_t free_from = 0;
    canvas_set_font(canvas, FontSecondary);
    for(uint16_t i = low; i < decoded->count; i++) {
        const BenchNote* note = &decoded->notes[i];
        const int32_t from = MAX(to_x(model, note->start), 0);
        const int32_t to = MIN(to_x(model, note->end), BENCH_WAVE_WIDTH - 1);
        if(from >= BENCH_WAVE_WIDTH) break;
        if(from < free_from) continue;
        char text[12];
        decoded->decoder->format(note, true, text, sizeof(text));
        const int32_t width = canvas_string_width(canvas, text);
        // Short ones may stand out, if there is room before the next.
        int32_t room = BENCH_WAVE_WIDTH;
        if(i + 1 < decoded->count) room = MIN(to_x(model, decoded->notes[i + 1].start), room);
        if(from + width + 1 <= room) {
            if(note->flags & BENCH_NOTE_ERROR) {
                canvas_draw_box(canvas, from, 56, width + 2, 8);
                canvas_set_color(canvas, ColorWhite);
            }
            canvas_draw_str(canvas, from + 1, 63, text);
            canvas_set_color(canvas, ColorBlack);
            free_from = from + width + 2;
        } else {
            canvas_draw_box(canvas, from, 59, MAX(to - from, 1), 2);
            free_from = from + 1;
        }
    }
}

static void wave_view_draw(Canvas* canvas, void* context) {
    WaveModel* model = context;
    canvas_clear(canvas);
    if(!model->capture || !model->channel_count) return;
    const BenchCapture* capture = model->capture;
    bench_wave_render(capture, left_edge(model), model->zoom, &model->wave);
    canvas_set_font(canvas, FontSecondary);

    // Where the cursor is: from the mark, or from the trigger
    char text[24], line[48];
    const uint32_t from = model->marked ? model->mark : capture->trigger;
    bench_format_time(text, sizeof(text), (int64_t)model->cursor - from, capture->rate);
    snprintf(line, sizeof(line), "%s%s", model->marked ? "<> " : "", text);
    canvas_draw_str(canvas, 0, 7, line);

    // The signal under it
    const uint8_t channel = model->channels[model->selected];
    BenchPeriod period;
    if(bench_wave_measure(capture, channel, model->cursor, &period)) {
        bench_format_rate(text, sizeof(text), (capture->rate + period.period / 2) / period.period);
        snprintf(
            line,
            sizeof(line),
            "%s %lu%%",
            text,
            (uint32_t)((uint64_t)period.high * 100 / period.period));
        canvas_draw_str_aligned(canvas, 127, 7, AlignRight, AlignBottom, line);
    }

    const uint8_t height = row_height(model);
    const uint8_t rows = rows_shown(model);
    for(uint8_t row = 0; row < rows; row++) {
        const uint8_t index = model->first + row;
        const int32_t top = TOP + row * height + 1;
        draw_channel(canvas, model, model->channels[index], top);
    }

    // Cursor, mark and trigger
    for(int32_t y = TOP; y < BOTTOM; y += 3)
        canvas_draw_dot(canvas, MIDDLE, y);
    if(model->marked) {
        const int32_t x = to_x(model, model->mark);
        if(x >= 0 && x < BENCH_WAVE_WIDTH) canvas_draw_line(canvas, x, TOP, x, BOTTOM);
    }
    const int32_t trigger = to_x(model, capture->trigger);
    if(trigger >= 0 && trigger < BENCH_WAVE_WIDTH) {
        canvas_draw_line(canvas, trigger - 1, TOP - 1, trigger + 1, TOP - 1);
        canvas_draw_dot(canvas, trigger, TOP);
    }

    // Labels in a column of their own, the selected one inverted
    canvas_set_color(canvas, ColorWhite);
    canvas_draw_box(canvas, 0, TOP, LABEL_SIZE + 1, BOTTOM - TOP);
    for(uint8_t row = 0; row < rows; row++) {
        const uint8_t index = model->first + row;
        const int32_t top = TOP + row * height;
        const bool selected = index == model->selected;
        canvas_set_color(canvas, ColorBlack);
        if(selected) {
            canvas_draw_box(canvas, 0, top, LABEL_SIZE, 9);
            canvas_set_color(canvas, ColorWhite);
        }
        canvas_draw_str(canvas, 1, top + 8, bench_pin_names[model->channels[index]]);
    }
    canvas_set_color(canvas, ColorBlack);

    if(model->decoded->decoder) {
        draw_notes(canvas, model);
    } else {
        // How long the screen is, for a feel of the scale
        bench_format_time(
            text, sizeof(text), bench_wave_samples(BENCH_WAVE_WIDTH, model->zoom), capture->rate);
        canvas_draw_str(canvas, 0, 63, "OK: menu");
        snprintf(line, sizeof(line), "width %s", text);
        canvas_draw_str_aligned(canvas, 127, 63, AlignRight, AlignBottom, line);
    }
}

static void model_move(WaveModel* model, int64_t samples) {
    const int64_t to = (int64_t)model->cursor + samples;
    model->cursor = CLAMP(to, (int64_t)model->capture->samples - 1, 0);
}

static void model_select(WaveModel* model, int8_t step) {
    const int8_t to = model->selected + step;
    if(to < 0 || to >= model->channel_count) return;
    model->selected = to;
    const uint8_t rows = rows_shown(model);
    if(model->selected < model->first) model->first = model->selected;
    if(model->selected >= model->first + rows) model->first = model->selected - rows + 1;
}

static bool wave_view_input(InputEvent* event, void* context) {
    WaveView* wave = context;
    if(event->key == InputKeyBack) return false;
    if(event->type != InputTypeShort && event->type != InputTypeLong &&
       event->type != InputTypeRepeat) {
        return false;
    }
    const bool held = event->type != InputTypeShort;
    if(event->key == InputKeyOk && !held) {
        if(wave->callback) wave->callback(wave->context);
        return true;
    }
    with_view_model(
        wave->view,
        WaveModel * model,
        {
            if(model->capture && model->capture->samples) {
                const uint8_t channel = model->channels[model->selected];
                switch(event->key) {
                case InputKeyLeft:
                case InputKeyRight: {
                    const bool right = event->key == InputKeyRight;
                    if(held) {
                        bench_wave_edge(
                            model->capture, channel, model->cursor, right, &model->cursor);
                    } else {
                        const int64_t step = MAX(bench_wave_samples(12, model->zoom), 1);
                        model_move(model, right ? step : -step);
                    }
                    break;
                }
                case InputKeyUp:
                    if(held) {
                        model_select(model, -1);
                    } else if(model->zoom > BENCH_ZOOM_MIN) {
                        model->zoom--;
                    }
                    break;
                case InputKeyDown:
                    if(held) {
                        model_select(model, 1);
                    } else if(model->zoom < bench_wave_fit(model->capture->samples)) {
                        model->zoom++;
                    }
                    break;
                case InputKeyOk:
                    if(event->type == InputTypeLong) {
                        model->marked = !model->marked;
                        model->mark = model->cursor;
                    }
                    break;
                default:
                    break;
                }
            }
        },
        true);
    return true;
}

WaveView* wave_view_alloc(void) {
    WaveView* wave = malloc(sizeof(WaveView));
    wave->view = view_alloc();
    view_allocate_model(wave->view, ViewModelTypeLocking, sizeof(WaveModel));
    view_set_context(wave->view, wave);
    view_set_draw_callback(wave->view, wave_view_draw);
    view_set_input_callback(wave->view, wave_view_input);
    return wave;
}

void wave_view_free(WaveView* wave) {
    view_free(wave->view);
    free(wave);
}

View* wave_view_get_view(WaveView* wave) {
    return wave->view;
}

void wave_view_set_callback(WaveView* wave, WaveViewCallback callback, void* context) {
    wave->callback = callback;
    wave->context = context;
}

void wave_view_set_capture(
    WaveView* wave,
    const BenchCapture* capture,
    const BenchDecoded* decoded) {
    with_view_model(
        wave->view,
        WaveModel * model,
        {
            memset(model, 0, sizeof(*model));
            model->capture = capture;
            model->decoded = decoded;
            const uint16_t channels = capture ? capture->channels : 0;
            const uint32_t samples = capture ? capture->samples : 0;
            for(uint8_t i = 0; i < BENCH_CHANNELS; i++) {
                if(channels & (1u << i)) model->channels[model->channel_count++] = i;
            }
            model->cursor = samples / 2;
            model->zoom = bench_wave_fit(samples);
        },
        false);
}

uint8_t wave_view_get_channel(WaveView* wave) {
    uint8_t channel = 0;
    with_view_model(
        wave->view, WaveModel * model, { channel = model->channels[model->selected]; }, false);
    return channel;
}

uint32_t wave_view_get_cursor(WaveView* wave) {
    uint32_t cursor = 0;
    with_view_model(wave->view, WaveModel * model, { cursor = model->cursor; }, false);
    return cursor;
}

void wave_view_go_to(WaveView* wave, uint32_t sample, uint32_t samples) {
    with_view_model(
        wave->view,
        WaveModel * model,
        {
            if(model->capture && model->capture->samples) {
                model->cursor = MIN(sample, model->capture->samples - 1);
                if(samples) model->zoom = bench_wave_fit(samples);
            }
        },
        true);
}
