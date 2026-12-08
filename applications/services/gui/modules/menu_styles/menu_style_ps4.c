#include "../menu_style_plugin.h"

#include <flipper_application/flipper_application.h>
#include <furi_hal_version.h>
#include <gui/elements.h>

static void
    menu_style_ps4_draw(Canvas* canvas, MenuModel* model, const MenuStyleHelpers* helpers) {
    size_t position = helpers->get_position(model);
    size_t items_count = helpers->items_count(model);
    FuriString* name = furi_string_alloc();

    canvas_set_font(canvas, FontSecondary);
    canvas_draw_str_aligned(canvas, 1, 1, AlignLeft, AlignTop, furi_hal_version_get_name_ptr());
    char str[12];
    snprintf(str, sizeof(str), "Level %i", helpers->dolphin_level());
    canvas_draw_str_aligned(canvas, 127, 1, AlignRight, AlignTop, str);
    for(int8_t i = -1; i <= 4; i++) {
        size_t shift_position = position + i;
        if(shift_position >= items_count) continue;
        const MenuItem* item = helpers->get_item(model, shift_position);
        size_t width = 20;
        size_t height = 20;
        size_t pos_x = 36;
        size_t pos_y = 27;
        if(i == 0) {
            width += 10;
            height += 10;
            pos_y += 2;
            canvas_draw_box(canvas, pos_x - width / 2, pos_y + height / 2, width, 9);
            canvas_set_color(canvas, ColorWhite);
            canvas_set_font(canvas, FontBatteryPercent);
            canvas_draw_str_aligned(
                canvas, pos_x, pos_y + height / 2 + 1, AlignCenter, AlignTop, "Start");

            canvas_set_color(canvas, ColorBlack);
            canvas_set_font(canvas, FontSecondary);
            helpers->get_name(item, name, true);
            size_t scroll_counter = helpers->scroll_counter(model, true);
            elements_scrollable_text_line(
                canvas,
                pos_x + width / 2 + 2,
                pos_y + height / 2 + 7,
                74,
                name,
                scroll_counter,
                false);
        } else {
            pos_x += (width + 1) * i + (i < 0 ? -6 : 6);
        }
        canvas_draw_frame(canvas, pos_x - width / 2, pos_y - height / 2, width, height);
        helpers->centered_icon(canvas, item, pos_x - 7, pos_y - 7, 14, 14);
    }
    elements_scrollbar_horizontal(canvas, 0, 64, 128, position, items_count);
    furi_string_free(name);
}

static void menu_style_ps4_input(
    const InputEvent* event,
    MenuModel* model,
    const MenuStyleHelpers* helpers) {
    size_t count = helpers->items_count(model);
    if(count == 0) return;

    size_t position = helpers->get_position(model);
    size_t vertical_offset = helpers->get_vertical_offset(model);

    switch(event->key) {
    case InputKeyLeft:
        if(position > 0) {
            position--;
            if(vertical_offset && vertical_offset == position) {
                vertical_offset--;
            }
        } else {
            position = count - 1;
            vertical_offset = count - 8;
        }
        helpers->set_vertical_offset(model, vertical_offset);
        break;
    case InputKeyRight:
        if(position < count - 1) {
            position++;
            if(vertical_offset < count - 8 && vertical_offset == position - 7) {
                vertical_offset++;
            }
        } else {
            position = 0;
            vertical_offset = 0;
        }
        helpers->set_vertical_offset(model, vertical_offset);
        break;
    default:
        break;
    }

    helpers->set_position(model, position);
}

static const MenuStylePlugin menu_style_ps4_plugin = {
    .draw = menu_style_ps4_draw,
    .input = menu_style_ps4_input,
};

static const FlipperAppPluginDescriptor menu_style_ps4_descriptor = {
    .appid = MENU_STYLE_PLUGIN_APP_ID,
    .ep_api_version = MENU_STYLE_PLUGIN_API_VERSION,
    .entry_point = &menu_style_ps4_plugin,
};

const FlipperAppPluginDescriptor* menu_style_ps4_ep(void) {
    return &menu_style_ps4_descriptor;
}
