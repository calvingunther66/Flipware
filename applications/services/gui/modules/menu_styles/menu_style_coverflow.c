#include "../menu_style_plugin.h"

#include <flipper_application/flipper_application.h>
#include <gui/elements.h>

static void
    menu_style_coverflow_draw(Canvas* canvas, MenuModel* model, const MenuStyleHelpers* helpers) {
    size_t position = helpers->get_position(model);
    size_t items_count = helpers->items_count(model);
    FuriString* name = furi_string_alloc();

    canvas_set_font(canvas, FontPrimary);

    // Draw frames
    canvas_set_bitmap_mode(canvas, true);
    canvas_draw_frame(canvas, 0, 0, 128, 64);
    canvas_draw_rframe(canvas, 45, 4, 38, 38, 3);

    // Draw left side albums
    canvas_draw_line(canvas, 5, 36, 1, 37);
    canvas_draw_line(canvas, 4, 9, 1, 8);
    canvas_draw_line(canvas, 6, 41, 17, 36);
    canvas_draw_line(canvas, 19, 41, 30, 36);
    canvas_draw_line(canvas, 32, 41, 43, 36);
    canvas_draw_line(canvas, 6, 4, 17, 9);
    canvas_draw_line(canvas, 19, 4, 30, 9);
    canvas_draw_line(canvas, 32, 4, 43, 9);
    canvas_draw_line(canvas, 5, 5, 5, 40);
    canvas_draw_line(canvas, 18, 5, 18, 40);
    canvas_draw_line(canvas, 31, 5, 31, 40);

    // Draw right side albums
    canvas_draw_line(canvas, 95, 41, 84, 36);
    canvas_draw_line(canvas, 108, 41, 97, 36);
    canvas_draw_line(canvas, 121, 41, 110, 36);
    canvas_draw_line(canvas, 84, 9, 95, 4);
    canvas_draw_line(canvas, 97, 9, 108, 4);
    canvas_draw_line(canvas, 110, 9, 121, 4);
    canvas_draw_line(canvas, 96, 5, 96, 40);
    canvas_draw_line(canvas, 109, 5, 109, 40);
    canvas_draw_line(canvas, 122, 5, 122, 40);
    canvas_draw_line(canvas, 123, 9, 126, 8);
    canvas_draw_line(canvas, 123, 36, 126, 37);

    const int32_t pos_x_center = 128 / 2;
    const int32_t pos_y_center = (64 / 2) + 1;
    const int32_t pos_y_offset = 10;
    const int32_t icon_size = 20;
    const int32_t side_icon_width = icon_size / 2;
    const int32_t padding_center_icon = 14;
    const int32_t spacing_between_icons = 3;
    const int32_t scale_base = 100;

    const MenuItem* center_item = NULL;

    // Draw 7 icons, where index 0 is the center icon
    // [-3, -2, -1, 0, 1, 2, 3]
    for(int8_t i = -3; i <= 3; i++) {
        size_t shift_position = (position + items_count + i) % items_count;
        const MenuItem* item = helpers->get_item(model, shift_position);

        int32_t pos_x = pos_x_center;
        int32_t pos_y = pos_y_center;

        int32_t scale_width = scale_base;
        int32_t scale_height = scale_base;

        if(i < 0) {
            // Left sided icons
            pos_x -= padding_center_icon;
            pos_x -= ((-i) * (side_icon_width + spacing_between_icons));
            pos_x -= (side_icon_width / 2) / 2;
            pos_y = (pos_y_center - icon_size / 2) - pos_y_offset;
            scale_width = 50;
        } else if(i > 0) {
            // Right sided icons
            pos_x += padding_center_icon;
            pos_x += (i * (side_icon_width + spacing_between_icons));
            pos_x -= side_icon_width;
            pos_y = (pos_y_center - icon_size / 2) - pos_y_offset;
            scale_width = 50;
        } else if(i == 0) {
            // Center icon
            pos_x -= icon_size / 2;
            pos_y = (pos_y_center - (icon_size / 2)) - pos_y_offset;
            // Scaling > 100% doesn't look good, keep 100% for now
            scale_width = scale_base; // TODO: 200%
            scale_height = scale_base; // TODO: 200%
            // Save center item pointer for later
            center_item = item;
        }

        // Draw the icon
        helpers->centered_icon_scaled(
            canvas, item, pos_x, pos_y, icon_size, icon_size, scale_width, scale_height);
    }

    // Draw label for center item
    if(center_item) {
        helpers->get_name(center_item, name, false);
        size_t scroll_counter = helpers->scroll_counter(model, true);
        elements_scrollable_text_line_centered(
            canvas,
            pos_x_center,
            (pos_y_center + icon_size / 2) + pos_y_offset + 1,
            124,
            name,
            scroll_counter,
            false,
            true);
    }

    // Add scrollbar element
    elements_scrollbar_horizontal(canvas, 0, 60, 128, position, items_count);
    furi_string_free(name);
}

static void menu_style_coverflow_input(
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

static const MenuStylePlugin menu_style_coverflow_plugin = {
    .draw = menu_style_coverflow_draw,
    .input = menu_style_coverflow_input,
};

static const FlipperAppPluginDescriptor menu_style_coverflow_descriptor = {
    .appid = MENU_STYLE_PLUGIN_APP_ID,
    .ep_api_version = MENU_STYLE_PLUGIN_API_VERSION,
    .entry_point = &menu_style_coverflow_plugin,
};

const FlipperAppPluginDescriptor* menu_style_coverflow_ep(void) {
    return &menu_style_coverflow_descriptor;
}
