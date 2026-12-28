#include "../menu_style_plugin.h"

#include <flipper_application/flipper_application.h>
#include <furi_hal.h>
#include <gui/elements.h>

#define LINES 4U

// A shell on a black screen: a prompt, the "ls" output around the selection, and the command
// that OK runs
static void
    menu_style_terminal_draw(Canvas* canvas, MenuModel* model, const MenuStyleHelpers* helpers) {
    const size_t position = helpers->get_position(model);
    const size_t items_count = helpers->items_count(model);
    FuriString* name = furi_string_alloc();

    canvas_draw_box(canvas, 0, 0, 128, 64);
    canvas_set_color(canvas, ColorWhite);
    canvas_set_font(canvas, FontKeyboard);

    char prompt[24];
    snprintf(prompt, sizeof(prompt), "%s:~$ ls", furi_hal_version_get_name_ptr());
    canvas_draw_str(canvas, 2, 9, prompt);

    // Keep the selection on the second line where the list allows it
    size_t first = position > 0 ? position - 1 : 0;
    if(first + LINES > items_count) {
        first = items_count > LINES ? items_count - LINES : 0;
    }
    for(size_t i = 0; i < LINES && first + i < items_count; i++) {
        const size_t index = first + i;
        const bool selected = index == position;
        const int32_t y = 11 + i * 10;
        if(selected) {
            canvas_draw_box(canvas, 0, y, 128, 10);
            canvas_set_color(canvas, ColorBlack);
        }
        char number[12];
        snprintf(number, sizeof(number), "%02u", (unsigned)(index + 1));
        canvas_draw_str(canvas, 2, y + 8, number);
        helpers->get_name(helpers->get_item(model, index), name, false);
        elements_scrollable_text_line(
            canvas, 20, y + 8, 106, name, helpers->scroll_counter(model, selected), false);
        canvas_set_color(canvas, ColorWhite);
    }

    helpers->get_name(helpers->get_item(model, position), name, true);
    furi_string_replace_all_str(name, " ", "_");
    furi_string_replace_at(name, 0, 0, "$ ./");
    elements_string_fit_width(canvas, name, 118);
    canvas_draw_str(canvas, 2, 61, furi_string_get_cstr(name));
    canvas_draw_box(canvas, 3 + canvas_string_width(canvas, furi_string_get_cstr(name)), 53, 5, 9);
    canvas_set_color(canvas, ColorBlack);

    furi_string_free(name);
}

static void menu_style_terminal_input(
    const InputEvent* event,
    MenuModel* model,
    const MenuStyleHelpers* helpers) {
    const size_t count = helpers->items_count(model);
    if(count == 0) return;

    size_t position = helpers->get_position(model);
    switch(event->key) {
    case InputKeyUp:
        position = position > 0 ? position - 1 : count - 1;
        break;
    case InputKeyDown:
        position = position < count - 1 ? position + 1 : 0;
        break;
    case InputKeyLeft:
        position = position > LINES ? position - LINES : 0;
        break;
    case InputKeyRight:
        position = position + LINES < count ? position + LINES : count - 1;
        break;
    default:
        break;
    }

    helpers->set_position(model, position);
}

static const MenuStylePlugin menu_style_terminal_plugin = {
    .draw = menu_style_terminal_draw,
    .input = menu_style_terminal_input,
};

static const FlipperAppPluginDescriptor menu_style_terminal_descriptor = {
    .appid = MENU_STYLE_PLUGIN_APP_ID,
    .ep_api_version = MENU_STYLE_PLUGIN_API_VERSION,
    .entry_point = &menu_style_terminal_plugin,
};

const FlipperAppPluginDescriptor* menu_style_terminal_ep(void) {
    return &menu_style_terminal_descriptor;
}
