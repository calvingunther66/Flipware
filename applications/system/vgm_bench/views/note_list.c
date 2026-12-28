#include "note_list.h"
#include "../helpers/bench_wave.h"

#include <furi.h>
#include <gui/elements.h>
#include <input/input.h>

#define LINES       6
#define LINE_HEIGHT 10

struct NoteList {
    View* view;
    NoteListCallback callback;
    void* context;
};

typedef struct {
    const BenchCapture* capture;
    const BenchDecoded* decoded;
    uint16_t selected;
    uint16_t first;
} NoteModel;

static void note_list_draw(Canvas* canvas, void* context) {
    const NoteModel* model = context;
    canvas_clear(canvas);
    canvas_set_font(canvas, FontSecondary);
    if(!model->decoded) return;
    const BenchDecoded* decoded = model->decoded;
    if(!decoded->count) {
        canvas_draw_str_aligned(canvas, 64, 32, AlignCenter, AlignCenter, "Nothing found");
        return;
    }
    for(uint8_t line = 0; line < LINES && model->first + line < decoded->count; line++) {
        const uint16_t index = model->first + line;
        const BenchNote* note = &decoded->notes[index];
        const int32_t top = 2 + line * LINE_HEIGHT;
        if(index == model->selected) {
            elements_slightly_rounded_box(canvas, 0, top - 1, 123, LINE_HEIGHT);
            canvas_set_color(canvas, ColorWhite);
        }
        char text[32];
        bench_format_time(
            text,
            sizeof(text),
            (int64_t)note->start - model->capture->trigger,
            model->capture->rate);
        canvas_draw_str(canvas, 2, top + 7, text);
        decoded->decoder->format(note, false, text, sizeof(text));
        canvas_draw_str(canvas, 52, top + 7, text);
        canvas_set_color(canvas, ColorBlack);
    }
    elements_scrollbar(canvas, model->selected, decoded->count);
}

static bool note_list_input(InputEvent* event, void* context) {
    NoteList* list = context;
    if(event->key == InputKeyBack) return false;
    if(event->type != InputTypeShort && event->type != InputTypeRepeat) return false;
    int32_t step = 0;
    uint16_t selected = 0;
    bool any = false;
    switch(event->key) {
    case InputKeyUp:
        step = -1;
        break;
    case InputKeyDown:
        step = 1;
        break;
    case InputKeyLeft:
        step = -LINES;
        break;
    case InputKeyRight:
        step = LINES;
        break;
    default:
        break;
    }
    with_view_model(
        list->view,
        NoteModel * model,
        {
            const int32_t count = model->decoded ? model->decoded->count : 0;
            any = count > 0;
            if(any) {
                const int32_t to = model->selected + step;
                model->selected = CLAMP(to, count - 1, 0);
                if(model->selected < model->first) model->first = model->selected;
                if(model->selected >= model->first + LINES) {
                    model->first = model->selected - LINES + 1;
                }
                selected = model->selected;
            }
        },
        true);
    if(event->key == InputKeyOk && event->type == InputTypeShort && any && list->callback) {
        list->callback(list->context, selected);
    }
    return true;
}

NoteList* note_list_alloc(void) {
    NoteList* list = malloc(sizeof(NoteList));
    list->view = view_alloc();
    view_allocate_model(list->view, ViewModelTypeLocking, sizeof(NoteModel));
    view_set_context(list->view, list);
    view_set_draw_callback(list->view, note_list_draw);
    view_set_input_callback(list->view, note_list_input);
    return list;
}

void note_list_free(NoteList* list) {
    view_free(list->view);
    free(list);
}

View* note_list_get_view(NoteList* list) {
    return list->view;
}

void note_list_set_callback(NoteList* list, NoteListCallback callback, void* context) {
    list->callback = callback;
    list->context = context;
}

void note_list_set(
    NoteList* list,
    const BenchCapture* capture,
    const BenchDecoded* decoded,
    uint32_t sample) {
    with_view_model(
        list->view,
        NoteModel * model,
        {
            memset(model, 0, sizeof(*model));
            model->capture = capture;
            model->decoded = decoded;
            if(decoded && decoded->count) {
                while(model->selected + 1 < decoded->count &&
                      decoded->notes[model->selected].start < sample) {
                    model->selected++;
                }
                const uint16_t last = decoded->count > LINES ? decoded->count - LINES : 0;
                model->first = MIN(model->selected, last);
            }
        },
        true);
}
