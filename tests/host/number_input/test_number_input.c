// Host test for typed characters in the GUI NumberInput (applications/services/gui/modules/number_input.c):
// a keyboard over RPC, such as the Video Game Module's desktop, types digits, a minus, Backspace and Enter.
// The real file is included, so the static ASCII callback can be called directly.
#include <furi.h>
// It prints int32_t with %ld, which is a wider type on the computer than on the Flipper
#define furi_string_printf(string, format, number) \
    furi_string_printf(string, format, (long)(number))
#include "number_input.c"

struct View {
    void* model;
    void* context;
    ViewAsciiCallback ascii;
    unsigned drawn;
};

struct Canvas {
    int unused;
};
struct Icon {
    int unused;
};
const Icon I_KeyBackspaceSelected_17x11, I_KeyBackspace_17x11, I_KeySaveBlockedSelected_22x11,
    I_KeySaveBlocked_22x11, I_KeySaveSelected_22x11, I_KeySave_22x11, I_KeySignSelected_21x11,
    I_KeySign_21x11;

// Nothing is drawn here
void canvas_set_color(Canvas* canvas, Color color) {
}
void canvas_set_font(Canvas* canvas, Font font) {
}
void canvas_draw_str(Canvas* canvas, int32_t x, int32_t y, const char* str) {
}
void canvas_draw_glyph(Canvas* canvas, int32_t x, int32_t y, uint16_t ch) {
}
void canvas_draw_icon(Canvas* canvas, int32_t x, int32_t y, const Icon* icon) {
}
void elements_slightly_rounded_frame(Canvas* canvas, int32_t x, int32_t y, size_t w, size_t h) {
}
void elements_slightly_rounded_box(Canvas* canvas, int32_t x, int32_t y, size_t w, size_t h) {
}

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
    UNUSED(view);
    UNUSED(callback);
}
void view_set_input_callback(View* view, ViewInputCallback callback) {
    UNUSED(view);
    UNUSED(callback);
}
void view_set_ascii_callback(View* view, ViewAsciiCallback callback) {
    view->ascii = callback;
}
void view_allocate_model(View* view, ViewModelType type, size_t size) {
    UNUSED(type);
    view->model = calloc(1, size);
}
void* view_get_model(View* view) {
    return view->model;
}
void view_commit_model(View* view, bool update) {
    view->drawn += update;
}

static int32_t result;
static unsigned results;

static void on_result(void* context, int32_t number) {
    UNUSED(context);
    result = number;
    results++;
}

static bool type(NumberInput* input, const char* text) {
    bool consumed = true;
    for(; *text; text++) {
        AsciiEvent event = {.value = (uint8_t)*text};
        consumed &= input->view->ascii(&event, input->view->context);
    }
    return consumed;
}

static void expect(NumberInput* input, const char* shown) {
    const NumberInputModel* model = input->view->model;
    const char* is = furi_string_get_cstr(model->text_buffer);
    if(strcmp(is, shown) != 0) {
        printf("FAIL: \"%s\" where \"%s\" should be\n", is, shown);
        exit(1);
    }
}

static void check(bool ok, const char* what) {
    if(ok) return;
    printf("FAIL: %s\n", what);
    exit(1);
}

int main(void) {
    NumberInput* input = number_input_alloc();
    check(input->view->ascii != NULL, "no callback for typed characters");

    number_input_set_result_callback(input, on_result, NULL, 0, 0, 1000);
    check(type(input, "123"), "digits not taken");
    expect(input, "123");
    type(input, "4"); // more than the limit
    expect(input, "123");
    type(input, "\b\b");
    expect(input, "1");
    type(input, "50\r");
    check(results == 1 && result == 150, "Enter gives another number");

    // What it has no key for goes back to the caller, and changes nothing
    const unsigned drawn = input->view->drawn;
    check(!type(input, "x") && !type(input, " ") && !type(input, "\x13"), "took a letter");
    check(!type(input, "-"), "a sign where no number is negative");
    expect(input, "150");
    check(input->view->drawn == drawn, "drawn again for nothing");

    number_input_set_result_callback(input, on_result, NULL, 0, -50, 50);
    type(input, "42");
    check(type(input, "-"), "sign not taken");
    expect(input, "-42");
    type(input, "\r");
    check(results == 2 && result == -42, "Enter gives another negative number");

    // Enter below the smallest number does nothing
    number_input_set_result_callback(input, on_result, NULL, 0, 10, 99);
    type(input, "5\r");
    check(results == 2, "a number that is too small was taken");
    type(input, "5\r");
    check(results == 3 && result == 55, "55 not taken");

    number_input_free(input);
    printf("number_input: OK\n");
    return 0;
}
