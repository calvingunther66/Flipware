#include "../menu_style_plugin.h"

#include <flipper_application/flipper_application.h>
#include <gui/elements.h>

static void
    menu_style_c64_draw(Canvas* canvas, MenuModel* model, const MenuStyleHelpers* helpers) {
    size_t position = helpers->get_position(model);
    size_t items_count = helpers->items_count(model);
    FuriString* name = furi_string_alloc();

    canvas_set_font(canvas, FontSecondary);
    canvas_draw_str_aligned(canvas, 64, 0, AlignCenter, AlignTop, "* FLIPPADORE 64 BASIC *");

    char memstr[29];
    snprintf(memstr, sizeof(memstr), "%d BASIC BYTES FREE", memmgr_get_free_heap());
    canvas_draw_str_aligned(canvas, 64, 9, AlignCenter, AlignTop, memstr);

    canvas_set_font(canvas, FontKeyboard);

    for(size_t i = 0; i < 2; i++) {
        for(size_t j = 0; j < 5; j++) {
            size_t index = i * 5 + j + (position - (position % 10));
            if(index >= items_count) continue;
            size_t y_off = (9 * j) + 13;
            size_t x_off = 64 * i;
            bool selected = index == position;
            size_t scroll_counter = helpers->scroll_counter(model, selected);
            if(selected) {
                canvas_draw_box(canvas, x_off, y_off + 4, 64, 9);
                canvas_set_color(canvas, ColorWhite);
            }
            const MenuItem* item = helpers->get_item(model, index);
            helpers->get_name(item, name, true);

            char indexstr[5];
            snprintf(indexstr, sizeof(indexstr), "%d.", index);
            furi_string_replace_at(name, 0, 0, indexstr);

            elements_scrollable_text_line(
                canvas, x_off + 2, y_off + 12, 60, name, scroll_counter, false);

            if(selected) {
                canvas_set_color(canvas, ColorBlack);
            }
        }
    }

    furi_string_free(name);
}

static void menu_style_c64_input(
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
        if((position % 10) < 5) {
            position = position + 5;
        } else {
            position = position - 5;
        }
        break;
    default:
        break;
    }

    helpers->set_position(model, position);
}

static const MenuStylePlugin menu_style_c64_plugin = {
    .draw = menu_style_c64_draw,
    .input = menu_style_c64_input,
};

static const FlipperAppPluginDescriptor menu_style_c64_descriptor = {
    .appid = MENU_STYLE_PLUGIN_APP_ID,
    .ep_api_version = MENU_STYLE_PLUGIN_API_VERSION,
    .entry_point = &menu_style_c64_plugin,
};

const FlipperAppPluginDescriptor* menu_style_c64_ep(void) {
    return &menu_style_c64_descriptor;
}
