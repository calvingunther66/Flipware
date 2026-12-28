#include "../menu_style_plugin.h"

#include <flipper_application/flipper_application.h>
#include <furi_hal.h>
#include <gui/elements.h>

#define LINES 5U

// A company terminal: cut corners, the selected item's icon in a target frame, staff-style
// numbers and a battery bar
static void
    menu_style_eurocorp_draw(Canvas* canvas, MenuModel* model, const MenuStyleHelpers* helpers) {
    const size_t position = helpers->get_position(model);
    const size_t items_count = helpers->items_count(model);
    FuriString* name = furi_string_alloc();

    // Header, cut at the lower right
    for(int32_t i = 0; i < 9; i++) {
        canvas_draw_line(canvas, 0, i, 60 - i, i);
    }
    canvas_draw_line(canvas, 52, 8, 127, 8);
    canvas_set_font(canvas, FontBatteryPercent);
    canvas_set_color(canvas, ColorWhite);
    canvas_draw_str(canvas, 2, 7, "EUROCORP");
    canvas_set_color(canvas, ColorBlack);
    char text[24];
    snprintf(text, sizeof(text), "LV %u", helpers->dolphin_level());
    canvas_draw_str_aligned(canvas, 126, 7, AlignRight, AlignBottom, text);

    // Target frame with the icon
    for(int32_t i = 0; i < 2; i++) {
        const int32_t x = i ? 36 : 2;
        const int32_t inward = i ? -8 : 8;
        canvas_draw_line(canvas, x, 13, x + inward, 13);
        canvas_draw_line(canvas, x, 13, x, 21);
        canvas_draw_line(canvas, x, 47, x + inward, 47);
        canvas_draw_line(canvas, x, 39, x, 47);
    }
    canvas_draw_line(canvas, 19, 13, 19, 16);
    canvas_draw_line(canvas, 19, 44, 19, 47);
    helpers->centered_icon(canvas, helpers->get_item(model, position), 2, 13, 35, 35);
    snprintf(text, sizeof(text), "%02u/%02u", (unsigned)(position + 1), (unsigned)items_count);
    canvas_draw_str_aligned(canvas, 19, 56, AlignCenter, AlignBottom, text);

    // Battery
    canvas_draw_frame(canvas, 2, 58, 35, 5);
    canvas_draw_box(canvas, 3, 59, 33 * furi_hal_power_get_pct() / 100, 3);

    // List, with the selection as a bar cut at both ends
    canvas_draw_line(canvas, 41, 9, 41, 63);
    canvas_set_font(canvas, FontSecondary);
    size_t first = position > LINES / 2 ? position - LINES / 2 : 0;
    if(first + LINES > items_count) {
        first = items_count > LINES ? items_count - LINES : 0;
    }
    for(size_t i = 0; i < LINES && first + i < items_count; i++) {
        const size_t index = first + i;
        const bool selected = index == position;
        const int32_t y = 10 + i * 11;
        if(selected) {
            canvas_draw_box(canvas, 44, y, 80, 10);
            for(int32_t cut = 0; cut < 4; cut++) {
                canvas_draw_line(canvas, 124 + cut, y, 124 + cut, y + 9 - cut * 2);
            }
            canvas_set_color(canvas, ColorWhite);
        }
        helpers->get_name(helpers->get_item(model, index), name, false);
        elements_scrollable_text_line(
            canvas, 46, y + 8, 78, name, helpers->scroll_counter(model, selected), false);
        canvas_set_color(canvas, ColorBlack);
    }

    furi_string_free(name);
}

static void menu_style_eurocorp_input(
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

static const MenuStylePlugin menu_style_eurocorp_plugin = {
    .draw = menu_style_eurocorp_draw,
    .input = menu_style_eurocorp_input,
};

static const FlipperAppPluginDescriptor menu_style_eurocorp_descriptor = {
    .appid = MENU_STYLE_PLUGIN_APP_ID,
    .ep_api_version = MENU_STYLE_PLUGIN_API_VERSION,
    .entry_point = &menu_style_eurocorp_plugin,
};

const FlipperAppPluginDescriptor* menu_style_eurocorp_ep(void) {
    return &menu_style_eurocorp_descriptor;
}
