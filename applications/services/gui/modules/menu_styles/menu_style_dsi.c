#include "../menu_style_plugin.h"

#include <flipper_application/flipper_application.h>
#include <gui/elements.h>

static void
    menu_style_dsi_draw(Canvas* canvas, MenuModel* model, const MenuStyleHelpers* helpers) {
    size_t position = helpers->get_position(model);
    size_t items_count = helpers->items_count(model);
    FuriString* name = furi_string_alloc();

    for(int8_t i = -2; i <= 2; i++) {
        size_t shift_position = (position + items_count + i) % items_count;
        const MenuItem* item = helpers->get_item(model, shift_position);
        size_t width = 24;
        size_t height = 26;
        int32_t pos_x = 64;
        int32_t pos_y = 36;
        if(i == 0) {
            width += 6;
            height += 4;
            elements_bold_rounded_frame(
                canvas, pos_x - width / 2, pos_y - height / 2, width, height + 5);
            canvas_set_font(canvas, FontBatteryPercent);
            canvas_draw_str_aligned(
                canvas, pos_x - 9, pos_y + height / 2 + 1, AlignCenter, AlignBottom, "S");
            canvas_draw_str_aligned(
                canvas, pos_x, pos_y + height / 2 + 1, AlignCenter, AlignBottom, "TAR");
            canvas_draw_str_aligned(
                canvas, pos_x + 9, pos_y + height / 2 + 1, AlignCenter, AlignBottom, "T");

            canvas_draw_rframe(canvas, 0, 0, 128, 18, 3);
            canvas_draw_line(canvas, 60, 18, 64, 26);
            canvas_draw_line(canvas, 64, 26, 68, 18);
            canvas_set_color(canvas, ColorWhite);
            canvas_draw_line(canvas, 60, 17, 68, 17);
            canvas_draw_box(canvas, 62, 21, 5, 2);
            canvas_set_color(canvas, ColorBlack);

            canvas_set_font(canvas, FontPrimary);
            helpers->get_name(item, name, false);
            size_t scroll_counter = helpers->scroll_counter(model, true);
            elements_scrollable_text_line_centered(
                canvas, pos_x, pos_y - height / 2 - 8, 124, name, scroll_counter, false, true);
        } else {
            pos_x += (width + 6) * i;
            pos_y += 2;
            elements_slightly_rounded_frame(
                canvas, pos_x - width / 2, pos_y - height / 2, width, height);
        }
        helpers->centered_icon(canvas, item, pos_x - 7, pos_y - 7, 14, 14);
    }
    elements_scrollbar_horizontal(canvas, 0, 64, 128, position, items_count);
    furi_string_free(name);
}

static void menu_style_dsi_input(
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

static const MenuStylePlugin menu_style_dsi_plugin = {
    .draw = menu_style_dsi_draw,
    .input = menu_style_dsi_input,
};

static const FlipperAppPluginDescriptor menu_style_dsi_descriptor = {
    .appid = MENU_STYLE_PLUGIN_APP_ID,
    .ep_api_version = MENU_STYLE_PLUGIN_API_VERSION,
    .entry_point = &menu_style_dsi_plugin,
};

const FlipperAppPluginDescriptor* menu_style_dsi_ep(void) {
    return &menu_style_dsi_descriptor;
}
