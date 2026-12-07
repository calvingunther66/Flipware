// Host test for the GUI TextInput draw callback (applications/services/gui/modules/text_input.c),
// roadmap 1.9 (#123), Unleashed #1239. Built with AddressSanitizer, so the old code fails it:
// it kept strlen() in a uint8_t and inserted the cursor into a VLA one byte too small.
//   - texts of 0 to 600 characters, the cursor everywhere: no memory error
//   - the text line shows the characters just before the cursor, past 255 characters too
// The real file is included, so the static draw callback can be called directly.
#include "text_input.c"

struct Canvas {
    int unused;
};
struct Icon {
    int unused;
};
struct View {
    void* model;
};
struct FuriTimer {
    int unused;
};

const Icon I_KeyBackspaceSelected_17x11, I_KeyBackspace_17x11, I_KeyKeyboardSelected_10x11,
    I_KeyKeyboard_10x11, I_KeySaveSelected_22x11, I_KeySave_22x11, I_WarningDolphin_45x42;

// What the callback drew on the text line (y = 22), the last call wins
static char text_line[1024];

size_t canvas_width(const Canvas* canvas) {
    UNUSED(canvas);
    return 128;
}
void canvas_clear(Canvas* canvas) {
    UNUSED(canvas);
    text_line[0] = '\0';
}
void canvas_set_color(Canvas* canvas, Color color) {
    UNUSED(canvas);
    UNUSED(color);
}
void canvas_set_font(Canvas* canvas, Font font) {
    UNUSED(canvas);
    UNUSED(font);
}
void canvas_draw_str(Canvas* canvas, int32_t x, int32_t y, const char* str) {
    UNUSED(canvas);
    if(y == 22 && x > 4) {
        // the text itself, drawn after a "..." prefix when the start is cut off
        snprintf(text_line, sizeof(text_line), "%s", str);
    } else if(y == 22 && text_line[0] == '\0') {
        snprintf(text_line, sizeof(text_line), "%s", str);
    }
}
uint16_t canvas_string_width(Canvas* canvas, const char* str) {
    UNUSED(canvas);
    return (uint16_t)(strlen(str) * 5); // FontSecondary is about 5 px a character
}
void canvas_draw_glyph(Canvas* canvas, int32_t x, int32_t y, uint16_t ch) {
    UNUSED(canvas);
    UNUSED(x);
    UNUSED(y);
    UNUSED(ch);
}
void canvas_draw_icon(Canvas* canvas, int32_t x, int32_t y, const Icon* icon) {
    UNUSED(canvas);
    UNUSED(x);
    UNUSED(y);
    UNUSED(icon);
}
void canvas_draw_box(Canvas* canvas, int32_t x, int32_t y, size_t width, size_t height) {
    UNUSED(canvas);
    UNUSED(x);
    UNUSED(y);
    UNUSED(width);
    UNUSED(height);
}
void canvas_draw_rframe(
    Canvas* canvas,
    int32_t x,
    int32_t y,
    size_t width,
    size_t height,
    size_t radius) {
    UNUSED(canvas);
    UNUSED(x);
    UNUSED(y);
    UNUSED(width);
    UNUSED(height);
    UNUSED(radius);
}
void elements_slightly_rounded_frame(Canvas* canvas, int32_t x, int32_t y, size_t w, size_t h) {
    canvas_draw_box(canvas, x, y, w, h);
}
void elements_slightly_rounded_box(Canvas* canvas, int32_t x, int32_t y, size_t w, size_t h) {
    canvas_draw_box(canvas, x, y, w, h);
}
void elements_multiline_text(Canvas* canvas, int32_t x, int32_t y, const char* text) {
    UNUSED(canvas);
    UNUSED(x);
    UNUSED(y);
    UNUSED(text);
}

View* view_alloc(void) {
    return calloc(1, sizeof(View));
}
void view_free(View* view) {
    free(view->model);
    free(view);
}
void view_set_context(View* view, void* context) {
    UNUSED(view);
    UNUSED(context);
}
void view_set_draw_callback(View* view, ViewDrawCallback callback) {
    UNUSED(view);
    UNUSED(callback);
}
void view_set_input_callback(View* view, ViewInputCallback callback) {
    UNUSED(view);
    UNUSED(callback);
}
void view_set_ascii_callback(View* view, ViewAsciiCallback callback) {
    UNUSED(view);
    UNUSED(callback);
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
FuriTimer* furi_timer_alloc(FuriTimerCallback func, FuriTimerType type, void* context) {
    UNUSED(func);
    UNUSED(type);
    UNUSED(context);
    return calloc(1, sizeof(FuriTimer));
}
void furi_timer_free(FuriTimer* instance) {
    free(instance);
}
void furi_timer_start(FuriTimer* instance, uint32_t ticks) {
    UNUSED(instance);
    UNUSED(ticks);
}
void furi_timer_stop(FuriTimer* instance) {
    UNUSED(instance);
}
uint32_t furi_kernel_get_tick_frequency(void) {
    return 1000;
}

static int failures = 0;

// A text where every position reads differently: "000 001 002 ..." cut to length
static void make_text(char* buf, size_t length) {
    for(size_t i = 0; i < length; i++) {
        size_t n = i / 4;
        const char* digits = "0123456789";
        switch(i % 4) {
        case 0:
            buf[i] = digits[(n / 100) % 10];
            break;
        case 1:
            buf[i] = digits[(n / 10) % 10];
            break;
        case 2:
            buf[i] = digits[n % 10];
            break;
        default:
            buf[i] = '_';
            break;
        }
    }
    buf[length] = '\0';
}

static void draw(TextInput* text_input) {
    Canvas canvas = {0};
    text_input_view_draw_callback(&canvas, view_get_model(text_input->view));
}

static void check_line_has_cursor_after(const char* text, size_t cursor, const char* what) {
    // The few characters just before the cursor must be on the line, right before '|'
    const char* bar = strchr(text_line, '|');
    if(!bar) {
        printf("FAIL %s: no cursor on the line \"%s\"\n", what, text_line);
        failures++;
        return;
    }
    size_t shown = (size_t)(bar - text_line);
    size_t want = MIN(cursor, (size_t)4);
    want = MIN(want, shown);
    if(memcmp(bar - want, text + cursor - want, want) != 0) {
        printf(
            "FAIL %s: line \"%s\" does not show \"%.*s\" before the cursor\n",
            what,
            text_line,
            (int)want,
            text + cursor - want);
        failures++;
    }
}

int main(void) {
    static char buffer[1024];
    static char text[1024];
    TextInput* text_input = text_input_alloc();
    unsigned long draws = 0;

    const size_t lengths[] = {
        0, 1, 10, 25, 26, 120, 127, 128, 200, 254, 255, 256, 257, 300, 511, 600};
    for(size_t l = 0; l < COUNT_OF(lengths); l++) {
        size_t length = lengths[l];
        make_text(text, length);
        for(size_t cursor = 0; cursor <= length; cursor++) {
            strcpy(buffer, text);
            text_input_set_result_callback(text_input, NULL, NULL, buffer, sizeof(buffer), false);
            TextInputModel* model = view_get_model(text_input->view);
            model->cursor_pos = cursor;
            draw(text_input);
            draws++;

            char what[64];
            snprintf(what, sizeof(what), "length %zu, cursor %zu", length, cursor);
            if(model->cursor_pos != cursor) {
                printf(
                    "FAIL %s: the draw moved the cursor to %zu\n",
                    what,
                    (size_t)model->cursor_pos);
                failures++;
            } else {
                check_line_has_cursor_after(text, cursor, what);
            }
        }
        // and the selected default text, which is drawn without a cursor
        strcpy(buffer, text);
        text_input_set_result_callback(text_input, NULL, NULL, buffer, sizeof(buffer), true);
        draw(text_input);
        draws++;
    }

    text_input_free(text_input);
    if(failures) {
        printf("%d failure(s) in %lu draws\n", failures, draws);
        return 1;
    }
    printf("OK: %lu draws, texts up to 600 characters, no memory errors\n", draws);
    return 0;
}
