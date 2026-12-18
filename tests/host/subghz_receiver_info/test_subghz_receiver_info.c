// Host regression test for applications/main/subghz/views/receiver_info.c:
// verifies Up/Down navigation events, conditional Send/Save/Geo button gating,
// Back pass-through, 1-based idx/total header rendering, and parse-error fallback.

#include "receiver_info.c"

#include <stdio.h>

struct Icon {
    int unused;
};

const Icon I_WarningDolphinFlip_45x42 = {0};

struct Canvas {
    char freq[32];
    char mod[32];
    char idx_header[32];
    char multiline[256];
    char error_str[64];
    bool drew_warning_icon;
    bool drew_geo;
    bool drew_send;
    bool drew_save;
};

struct View {
    void* model;
    void* context;
    ViewDrawCallback draw_cb;
    ViewInputCallback input_cb;
};

View* view_alloc(void) {
    return calloc(1, sizeof(View));
}

void view_free(View* view) {
    free(view->model);
    free(view);
}

void view_set_context(View* view, void* context) {
    view->context = context;
}

void view_set_draw_callback(View* view, ViewDrawCallback callback) {
    view->draw_cb = callback;
}

void view_set_input_callback(View* view, ViewInputCallback callback) {
    view->input_cb = callback;
}

void view_allocate_model(View* view, ViewModelType type, size_t size) {
    UNUSED(type);
    view->model = calloc(1, size);
}

void* view_get_model(View* view) {
    return view->model;
}

void view_commit_model(View* view, bool update) {
    UNUSED(view);
    UNUSED(update);
}

void canvas_clear(Canvas* canvas) {
    memset(canvas, 0, sizeof(*canvas));
}

void canvas_set_color(Canvas* canvas, Color color) {
    UNUSED(canvas);
    UNUSED(color);
}

void canvas_set_font(Canvas* canvas, Font font) {
    UNUSED(canvas);
    UNUSED(font);
}

void canvas_draw_str_aligned(
    Canvas* canvas,
    int32_t x,
    int32_t y,
    Align horizontal,
    Align vertical,
    const char* str) {
    UNUSED(horizontal);
    UNUSED(vertical);
    if(x == 78 && y == 0) {
        snprintf(canvas->freq, sizeof(canvas->freq), "%s", str);
    } else if(x == 113 && y == 0) {
        snprintf(canvas->mod, sizeof(canvas->mod), "%s", str);
    } else if(x == 127 && y == 10) {
        snprintf(canvas->idx_header, sizeof(canvas->idx_header), "%s", str);
    } else if(x == 13 && y == 8) {
        snprintf(canvas->error_str, sizeof(canvas->error_str), "%s", str);
    }
}

void canvas_draw_icon(Canvas* canvas, int32_t x, int32_t y, const void* icon) {
    if(x == 83 && y == 22 && icon == &I_WarningDolphinFlip_45x42) {
        canvas->drew_warning_icon = true;
    }
}

void elements_multiline_text_aligned(
    Canvas* canvas,
    int32_t x,
    int32_t y,
    Align horizontal,
    Align vertical,
    const char* text) {
    UNUSED(horizontal);
    UNUSED(vertical);
    if(x == 0 && y == 0) {
        snprintf(canvas->multiline, sizeof(canvas->multiline), "%s", text);
    }
}

void elements_button_left(Canvas* canvas, const char* str) {
    if(strcmp(str, "Geo") == 0) canvas->drew_geo = true;
}

void elements_button_center(Canvas* canvas, const char* str) {
    if(strcmp(str, "Send") == 0) canvas->drew_send = true;
}

void elements_button_right(Canvas* canvas, const char* str) {
    if(strcmp(str, "Save") == 0) canvas->drew_save = true;
}

typedef struct {
    SubGhzCustomEvent last_event;
    unsigned count;
} EventLog;

static void event_cb(SubGhzCustomEvent event, void* context) {
    EventLog* log = context;
    log->last_event = event;
    log->count++;
}

static bool send_input(SubGhzViewReceiverInfo* view_obj, InputKey key, InputType type) {
    View* view = subghz_view_receiver_info_get_view(view_obj);
    InputEvent ev = {.key = key, .type = type};
    return view->input_cb(&ev, view->context);
}

static void render(SubGhzViewReceiverInfo* view_obj, Canvas* canvas) {
    View* view = subghz_view_receiver_info_get_view(view_obj);
    view->draw_cb(canvas, view->model);
}

int main(void) {
    SubGhzViewReceiverInfo* info = subghz_view_receiver_info_alloc();
    EventLog log = {0};
    subghz_view_receiver_info_set_callback(info, event_cb, &log);

    Canvas canvas = {0};

    // 1. Normal state with all buttons enabled
    subghz_view_receiver_info_set_data(
        info, "Princeton 24b\nKey:123456", "433.92", "AM", 0, 5, true, true, true);
    render(info, &canvas);
    assert(strcmp(canvas.freq, "433.92") == 0);
    assert(strcmp(canvas.mod, "AM") == 0);
    assert(strcmp(canvas.idx_header, "1/5") == 0);
    assert(strcmp(canvas.multiline, "Princeton 24b\nKey:123456") == 0);
    assert(canvas.drew_geo);
    assert(canvas.drew_send);
    assert(canvas.drew_save);
    assert(!canvas.drew_warning_icon);

    // 2. Lightweight index update preserves protocol text
    subghz_view_receiver_info_update_index(info, 2, 7);
    render(info, &canvas);
    assert(strcmp(canvas.idx_header, "3/7") == 0);
    assert(strcmp(canvas.multiline, "Princeton 24b\nKey:123456") == 0);

    // 3. Up/Down navigation (Short and Repeat)
    assert(send_input(info, InputKeyUp, InputTypeShort));
    assert(log.count == 1 && log.last_event == SubGhzCustomEventSceneReceiverInfoPrev);
    assert(send_input(info, InputKeyUp, InputTypeRepeat));
    assert(log.count == 2 && log.last_event == SubGhzCustomEventSceneReceiverInfoPrev);
    assert(send_input(info, InputKeyDown, InputTypeShort));
    assert(log.count == 3 && log.last_event == SubGhzCustomEventSceneReceiverInfoNext);
    assert(send_input(info, InputKeyDown, InputTypeRepeat));
    assert(log.count == 4 && log.last_event == SubGhzCustomEventSceneReceiverInfoNext);

    // 4. Back key passes through (not consumed)
    assert(!send_input(info, InputKeyBack, InputTypeShort));
    assert(log.count == 4);

    // 5. Action buttons emit expected events when enabled
    assert(send_input(info, InputKeyOk, InputTypePress));
    assert(log.count == 5 && log.last_event == SubGhzCustomEventSceneReceiverInfoTxStart);
    assert(send_input(info, InputKeyOk, InputTypeRelease));
    assert(log.count == 6 && log.last_event == SubGhzCustomEventSceneReceiverInfoTxStop);
    assert(send_input(info, InputKeyRight, InputTypeShort));
    assert(log.count == 7 && log.last_event == SubGhzCustomEventSceneReceiverInfoSave);
    assert(send_input(info, InputKeyLeft, InputTypeShort));
    assert(log.count == 8 && log.last_event == SubGhzCustomEventSceneReceiverInfoSats);

    // 6. Action buttons are suppressed when disabled
    subghz_view_receiver_info_set_data(
        info, "Weather 32b", "315.00", "FM", 4, 5, false, false, false);
    render(info, &canvas);
    assert(strcmp(canvas.idx_header, "5/5") == 0);
    assert(!canvas.drew_geo && !canvas.drew_send && !canvas.drew_save);
    assert(!send_input(info, InputKeyOk, InputTypePress));
    assert(!send_input(info, InputKeyRight, InputTypeShort));
    assert(!send_input(info, InputKeyLeft, InputTypeShort));
    assert(log.count == 8);

    // 7. Parse error fallback with non-empty history still shows idx/total and allows Up/Down
    subghz_view_receiver_info_set_error(info, 1, 5);
    render(info, &canvas);
    assert(canvas.drew_warning_icon);
    assert(strcmp(canvas.error_str, "Error history parse.") == 0);
    assert(strcmp(canvas.idx_header, "2/5") == 0);
    assert(!canvas.drew_geo && !canvas.drew_send && !canvas.drew_save);
    assert(send_input(info, InputKeyDown, InputTypeShort));
    assert(log.count == 9 && log.last_event == SubGhzCustomEventSceneReceiverInfoNext);

    // 8. Parse error with empty history omits idx/total
    subghz_view_receiver_info_set_error(info, 0, 0);
    render(info, &canvas);
    assert(canvas.drew_warning_icon);
    assert(canvas.idx_header[0] == '\0');

    subghz_view_receiver_info_free(info);
    printf("subghz_receiver_info host tests passed!\n");
    return 0;
}
