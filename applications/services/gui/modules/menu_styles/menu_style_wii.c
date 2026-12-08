#include "../menu_style_plugin.h"

#include <flipper_application/flipper_application.h>
#include <gui/elements.h>

static void
    menu_style_wii_draw(Canvas* canvas, MenuModel* model, const MenuStyleHelpers* helpers) {
    size_t position = helpers->get_position(model);
    size_t items_count = helpers->items_count(model);
    size_t shift_position;
    if(items_count > 6 && position >= 4) {
        if(position >= items_count - 2 + (items_count % 2)) {
            shift_position = position - (position % 2) - 4;
        } else {
            shift_position = position - (position % 2) - 2;
        }
    } else {
        shift_position = 0;
    }

    FuriString* name = furi_string_alloc();
    canvas_set_font(canvas, FontSecondary);
    for(uint8_t i = 0; i < 6; i++) {
        size_t item_i = shift_position + i;
        if(item_i >= items_count) continue;
        size_t x_off = (i / 2) * 43 + 1;
        size_t y_off = (i % 2) * 32;
        bool selected = item_i == position;
        if(selected) {
            elements_slightly_rounded_box(canvas, 0 + x_off, 0 + y_off, 40, 30);
            canvas_set_color(canvas, ColorWhite);
        }
        const MenuItem* item = helpers->get_item(model, item_i);
        helpers->centered_icon(canvas, item, x_off, y_off, 40, 20);
        helpers->get_name(item, name, true);
        size_t scroll_counter = helpers->scroll_counter(model, selected);
        elements_scrollable_text_line_centered(
            canvas, 20 + x_off, 26 + y_off, 36, name, scroll_counter, false, true);
        if(selected) {
            canvas_set_color(canvas, ColorBlack);
        } else {
            elements_frame(canvas, 0 + x_off, 0 + y_off, 40, 30);
        }
    }
    furi_string_free(name);
}

static void menu_style_wii_input(
    const InputEvent* event,
    MenuModel* model,
    const MenuStyleHelpers* helpers) {
    size_t count = helpers->items_count(model);
    if(count == 0) return;

    size_t position = helpers->get_position(model);
    switch(event->key) {
    case InputKeyUp:
    case InputKeyDown:
        if(position % 2 || (position == count - 1 && count % 2)) {
            position--;
        } else {
            position++;
        }
        break;
    case InputKeyLeft:
        if(position < 2) {
            if(count % 2) {
                position = count - 1;
            } else {
                position = count - 2 + position % 2;
            }
        } else {
            position -= 2;
        }
        break;
    case InputKeyRight:
        if(count % 2) {
            if(position == count - 1) {
                position = 0;
            } else if(position == count - 2) {
                position = count - 1;
            } else {
                position += 2;
            }
        } else {
            position += 2;
            if(position >= count) {
                position = position % 2;
            }
        }
        break;
    default:
        break;
    }

    helpers->set_position(model, position);
}

static const MenuStylePlugin menu_style_wii_plugin = {
    .draw = menu_style_wii_draw,
    .input = menu_style_wii_input,
};

static const FlipperAppPluginDescriptor menu_style_wii_descriptor = {
    .appid = MENU_STYLE_PLUGIN_APP_ID,
    .ep_api_version = MENU_STYLE_PLUGIN_API_VERSION,
    .entry_point = &menu_style_wii_plugin,
};

const FlipperAppPluginDescriptor* menu_style_wii_ep(void) {
    return &menu_style_wii_descriptor;
}
