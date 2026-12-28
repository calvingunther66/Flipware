#include "../menu_style_plugin.h"

#include <flipper_application/flipper_application.h>
#include <gui/elements.h>

#define COLUMNS     4U
#define ROWS        2U
#define CELL_WIDTH  32
#define CELL_HEIGHT 26

// A page of icons under a title bar with the name of the selected one
static void
    menu_style_grid_draw(Canvas* canvas, MenuModel* model, const MenuStyleHelpers* helpers) {
    const size_t position = helpers->get_position(model);
    const size_t items_count = helpers->items_count(model);
    const size_t page = position / (COLUMNS * ROWS);
    const size_t pages = (items_count - 1) / (COLUMNS * ROWS) + 1;
    FuriString* name = furi_string_alloc();

    char counter[24];
    snprintf(counter, sizeof(counter), "%u/%u", (unsigned)(page + 1), (unsigned)pages);

    canvas_draw_box(canvas, 0, 0, 128, 11);
    canvas_set_color(canvas, ColorWhite);
    canvas_set_font(canvas, FontSecondary);
    canvas_draw_str_aligned(canvas, 126, 9, AlignRight, AlignBottom, counter);
    helpers->get_name(helpers->get_item(model, position), name, false);
    elements_scrollable_text_line(
        canvas,
        2,
        9,
        120 - canvas_string_width(canvas, counter),
        name,
        helpers->scroll_counter(model, true),
        false);
    canvas_set_color(canvas, ColorBlack);

    for(size_t i = 0; i < COLUMNS * ROWS; i++) {
        const size_t index = page * COLUMNS * ROWS + i;
        if(index >= items_count) break;
        const int32_t x = (i % COLUMNS) * CELL_WIDTH;
        const int32_t y = 12 + (i / COLUMNS) * CELL_HEIGHT;
        if(index == position) {
            elements_bold_rounded_frame(canvas, x + 3, y, CELL_WIDTH - 7, CELL_HEIGHT - 2);
        }
        helpers->centered_icon(
            canvas, helpers->get_item(model, index), x, y, CELL_WIDTH, CELL_HEIGHT);
    }

    furi_string_free(name);
}

static void menu_style_grid_input(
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

static const MenuStylePlugin menu_style_grid_plugin = {
    .draw = menu_style_grid_draw,
    .input = menu_style_grid_input,
};

static const FlipperAppPluginDescriptor menu_style_grid_descriptor = {
    .appid = MENU_STYLE_PLUGIN_APP_ID,
    .ep_api_version = MENU_STYLE_PLUGIN_API_VERSION,
    .entry_point = &menu_style_grid_plugin,
};

const FlipperAppPluginDescriptor* menu_style_grid_ep(void) {
    return &menu_style_grid_descriptor;
}
