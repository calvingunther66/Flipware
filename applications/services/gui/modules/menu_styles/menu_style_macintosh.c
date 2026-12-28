#include "../menu_style_plugin.h"

#include <flipper_application/flipper_application.h>
#include <furi_hal.h>
#include <gui/elements.h>
#include <locale/locale.h>
#include <momentum/momentum.h>

#define COLUMNS    3U
#define CELL_WIDTH 40

static void macintosh_draw_clock(Canvas* canvas) {
    DateTime now;
    furi_hal_rtc_get_datetime(&now);
    uint8_t hour = now.hour;
    if(locale_get_time_format() == LocaleTimeFormat12h) {
        if(hour > 12) hour -= 12;
        if(hour == 0 && !momentum_settings.midnight_format_00) hour = 12;
    }
    char clock[8];
    snprintf(clock, sizeof(clock), "%u:%02u", hour, now.minute);
    canvas_draw_str_aligned(canvas, 125, 8, AlignRight, AlignBottom, clock);
}

// An early desktop: menu bar, one window with a striped title bar, icons with labels under them
static void
    menu_style_macintosh_draw(Canvas* canvas, MenuModel* model, const MenuStyleHelpers* helpers) {
    const size_t position = helpers->get_position(model);
    const size_t items_count = helpers->items_count(model);
    const size_t row = position / COLUMNS;
    FuriString* name = furi_string_alloc();

    // Menu bar
    canvas_set_font(canvas, FontSecondary);
    canvas_draw_str(canvas, 4, 8, "File");
    canvas_draw_str(canvas, 26, 8, "Edit");
    canvas_draw_str(canvas, 49, 8, "View");
    macintosh_draw_clock(canvas);
    canvas_draw_line(canvas, 0, 10, 127, 10);

    // Window with title, close box and shadow
    canvas_draw_frame(canvas, 1, 13, 125, 50);
    canvas_draw_line(canvas, 126, 15, 126, 63);
    canvas_draw_line(canvas, 3, 63, 126, 63);
    for(int32_t y = 15; y <= 21; y += 2) {
        canvas_draw_line(canvas, 3, y, 123, y);
    }
    canvas_draw_line(canvas, 1, 23, 125, 23);
    const char* title = "Flipware HD";
    const int32_t title_width = canvas_string_width(canvas, title);
    canvas_set_color(canvas, ColorWhite);
    canvas_draw_box(canvas, 6, 14, 9, 9);
    canvas_draw_box(canvas, 63 - title_width / 2 - 3, 14, title_width + 6, 9);
    canvas_set_color(canvas, ColorBlack);
    canvas_draw_frame(canvas, 7, 15, 7, 7);
    canvas_draw_str(canvas, 63 - title_width / 2, 22, title);

    for(size_t i = 0; i < COLUMNS; i++) {
        const size_t index = row * COLUMNS + i;
        if(index >= items_count) break;
        const bool selected = index == position;
        const MenuItem* item = helpers->get_item(model, index);
        const int32_t x = 3 + i * CELL_WIDTH;

        if(selected) {
            canvas_draw_rframe(canvas, x + 9, 25, CELL_WIDTH - 18, 22, 3);
        }
        helpers->centered_icon(canvas, item, x, 25, CELL_WIDTH, 22);

        helpers->get_name(item, name, true);
        int32_t width = canvas_string_width(canvas, furi_string_get_cstr(name));
        if(width > CELL_WIDTH - 4) width = CELL_WIDTH - 4;
        if(selected) {
            canvas_draw_box(canvas, x + (CELL_WIDTH - width) / 2 - 2, 49, width + 3, 11);
            canvas_set_color(canvas, ColorWhite);
        }
        elements_scrollable_text_line_centered(
            canvas,
            x + CELL_WIDTH / 2,
            58,
            CELL_WIDTH - 4,
            name,
            helpers->scroll_counter(model, selected),
            !selected,
            true);
        canvas_set_color(canvas, ColorBlack);
    }

    // Scroll bar of the window
    canvas_draw_line(canvas, 122, 24, 122, 62);
    const size_t rows = (items_count - 1) / COLUMNS + 1;
    const int32_t thumb = rows > 1 ? 24 + (int32_t)(33 * row / (rows - 1)) : 24;
    canvas_draw_box(canvas, 122, thumb, 4, 6);

    furi_string_free(name);
}

static void menu_style_macintosh_input(
    const InputEvent* event,
    MenuModel* model,
    const MenuStyleHelpers* helpers) {
    const size_t count = helpers->items_count(model);
    if(count == 0) return;

    const size_t columns = COLUMNS;
    size_t position = helpers->get_position(model);
    switch(event->key) {
    case InputKeyLeft:
        position = position > 0 ? position - 1 : count - 1;
        break;
    case InputKeyRight:
        position = position < count - 1 ? position + 1 : 0;
        break;
    case InputKeyUp:
        if(position >= columns) {
            position -= columns;
        } else {
            // Same column in the last row, or in the one above if the last is too short
            position += (count - 1 - position) / columns * columns;
        }
        break;
    case InputKeyDown:
        if(position + columns < count) {
            position += columns;
        } else if(position / columns < (count - 1) / columns) {
            // The last row is too short for this column
            position = count - 1;
        } else {
            position %= columns;
        }
        break;
    default:
        break;
    }

    helpers->set_position(model, position);
}

static const MenuStylePlugin menu_style_macintosh_plugin = {
    .draw = menu_style_macintosh_draw,
    .input = menu_style_macintosh_input,
};

static const FlipperAppPluginDescriptor menu_style_macintosh_descriptor = {
    .appid = MENU_STYLE_PLUGIN_APP_ID,
    .ep_api_version = MENU_STYLE_PLUGIN_API_VERSION,
    .entry_point = &menu_style_macintosh_plugin,
};

const FlipperAppPluginDescriptor* menu_style_macintosh_ep(void) {
    return &menu_style_macintosh_descriptor;
}
