#include "../menu_style_plugin.h"

#include <flipper_application/flipper_application.h>
#include <gui/elements.h>

static void
    menu_style_compact_draw(Canvas* canvas, MenuModel* model, const MenuStyleHelpers* helpers) {
    size_t position = helpers->get_position(model);
    size_t items_count = helpers->items_count(model);
    FuriString* name = furi_string_alloc();

    canvas_set_font(canvas, FontBatteryPercent);

    for(size_t i = 0; i < 2; i++) {
        for(size_t j = 0; j < 8; j++) {
            size_t index = i * 8 + j + (position - (position % 16));
            if(index >= items_count) continue;
            size_t y_off = 8 * j;
            size_t x_off = 64 * i;
            bool selected = index == position;
            size_t scroll_counter = helpers->scroll_counter(model, selected);
            if(selected) {
                canvas_draw_box(canvas, x_off, y_off, 64, 8);
                canvas_set_color(canvas, ColorWhite);
            }
            const MenuItem* item = helpers->get_item(model, index);
            helpers->get_name(item, name, true);

            elements_scrollable_text_line(
                canvas, x_off + 1, y_off + 7, 62, name, scroll_counter, false);

            if(selected) {
                canvas_set_color(canvas, ColorBlack);
            }
        }
    }

    furi_string_free(name);
}

static void menu_style_compact_input(
    const InputEvent* event,
    MenuModel* model,
    const MenuStyleHelpers* helpers) {
    size_t count = helpers->items_count(model);
    if(count == 0) return;

    size_t position = helpers->get_position(model);
    switch(event->key) {
    case InputKeyUp:
        if(position > 0) {
            position--;
        } else {
            position = count - 1;
        }
        break;
    case InputKeyDown:
        if(position < count - 1) {
            position++;
        } else {
            position = 0;
        }
        break;
    case InputKeyLeft:
    case InputKeyRight:
        if((position % 16) < 8) {
            position = position + 8;
        } else {
            position = position - 8;
        }
        break;
    default:
        break;
    }

    helpers->set_position(model, position);
}

static const MenuStylePlugin menu_style_compact_plugin = {
    .draw = menu_style_compact_draw,
    .input = menu_style_compact_input,
};

static const FlipperAppPluginDescriptor menu_style_compact_descriptor = {
    .appid = MENU_STYLE_PLUGIN_APP_ID,
    .ep_api_version = MENU_STYLE_PLUGIN_API_VERSION,
    .entry_point = &menu_style_compact_plugin,
};

const FlipperAppPluginDescriptor* menu_style_compact_ep(void) {
    return &menu_style_compact_descriptor;
}
