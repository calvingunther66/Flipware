#include "../menu_style_plugin.h"

#include <flipper_application/flipper_application.h>
#include <furi_hal_rtc.h>
#include <gui/elements.h>

static void
    menu_style_vertical_draw(Canvas* canvas, MenuModel* model, const MenuStyleHelpers* helpers) {
    size_t position = helpers->get_position(model);
    size_t items_count = helpers->items_count(model);
    FuriString* name = furi_string_alloc();

    helpers->set_orientation(canvas, CanvasOrientationVertical);
    size_t shift_position = helpers->get_vertical_offset(model);
    if(shift_position >= position || shift_position + 7 <= position) {
        // In case vertical_offset is out of sync due to changing menu styles
        shift_position = CLAMP(MAX((int32_t)position - 4, 0), MAX((int32_t)items_count - 8, 0), 0);
        helpers->set_vertical_offset(model, shift_position);
    }
    canvas_set_font(canvas, FontSecondary);
    for(size_t i = 0; i < 8; i++) {
        size_t item_i = shift_position + i;
        if(item_i >= items_count) continue;
        size_t y_off = 16 * i;
        bool selected = item_i == position;
        if(selected) {
            elements_slightly_rounded_box(canvas, 0, y_off, 64, 16);
            canvas_set_color(canvas, ColorWhite);
        }
        const MenuItem* item = helpers->get_item(model, item_i);
        helpers->centered_icon(canvas, item, 0, y_off, 16, 16);
        helpers->get_name(item, name, true);
        size_t scroll_counter = helpers->scroll_counter(model, selected);
        elements_scrollable_text_line(canvas, 17, y_off + 12, 46, name, scroll_counter, false);
        if(selected) {
            canvas_set_color(canvas, ColorBlack);
        }
    }
    helpers->set_orientation(canvas, CanvasOrientationHorizontal);
    furi_string_free(name);
}

static void menu_style_vertical_input(
    const InputEvent* event,
    MenuModel* model,
    const MenuStyleHelpers* helpers) {
    size_t count = helpers->items_count(model);
    if(count == 0) return;

    InputKey key = event->key;
    if(furi_hal_rtc_is_flag_set(FuriHalRtcFlagHandOrient)) {
        if(key == InputKeyLeft) {
            key = InputKeyRight;
        } else if(key == InputKeyRight) {
            key = InputKeyLeft;
        }
    }

    size_t position = helpers->get_position(model);
    size_t vertical_offset = helpers->get_vertical_offset(model);

    switch(key) {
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

static const MenuStylePlugin menu_style_vertical_plugin = {
    .draw = menu_style_vertical_draw,
    .input = menu_style_vertical_input,
};

static const FlipperAppPluginDescriptor menu_style_vertical_descriptor = {
    .appid = MENU_STYLE_PLUGIN_APP_ID,
    .ep_api_version = MENU_STYLE_PLUGIN_API_VERSION,
    .entry_point = &menu_style_vertical_plugin,
};

const FlipperAppPluginDescriptor* menu_style_vertical_ep(void) {
    return &menu_style_vertical_descriptor;
}
