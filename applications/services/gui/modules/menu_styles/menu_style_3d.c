#include "../menu_style_plugin.h"

#include <flipper_application/flipper_application.h>
#include <gui/elements.h>

#define HORIZON 27

static void draw_box_3d(Canvas* canvas, int32_t x, int32_t y, int32_t size, int32_t depth) {
    // Front face, hiding what is behind it, then the top and the side towards the middle
    const int32_t side = depth < 0 ? x : x + size - 1;
    const int32_t rise = depth < 0 ? -depth : depth;
    canvas_set_color(canvas, ColorWhite);
    canvas_draw_box(canvas, x, y, size, size);
    canvas_set_color(canvas, ColorBlack);
    canvas_draw_frame(canvas, x, y, size, size);
    canvas_draw_line(canvas, x, y, x + depth, y - rise);
    canvas_draw_line(canvas, x + size - 1, y, x + size - 1 + depth, y - rise);
    canvas_draw_line(canvas, x + depth, y - rise, x + size - 1 + depth, y - rise);
    canvas_draw_line(canvas, side, y + size - 1, side + depth, y + size - 1 - rise);
    canvas_draw_line(canvas, side + depth, y - rise, side + depth, y + size - 1 - rise);
}

// Boxes on a floor that runs to the horizon, the selected one up front
static void menu_style_3d_draw(Canvas* canvas, MenuModel* model, const MenuStyleHelpers* helpers) {
    const size_t position = helpers->get_position(model);
    const size_t items_count = helpers->items_count(model);
    FuriString* name = furi_string_alloc();

    // Floor: lines towards one point on the horizon, rows closing up with distance
    for(int32_t x = -96; x <= 224; x += 32) {
        canvas_draw_line(canvas, 64 + (x - 64) / 6, HORIZON, x, 63);
    }
    for(int32_t i = 0, y = HORIZON; y < 64; i++, y += 1 + i * 2) {
        canvas_draw_line(canvas, 0, y, 127, y);
    }

    // Far to near, so that nearer boxes cover the ones behind
    static const struct {
        int8_t offset;
        uint8_t x;
        uint8_t y;
        uint8_t size;
        int8_t depth;
    } boxes[] = {
        {-2, 3, 18, 18, 3},
        {2, 107, 18, 18, -3},
        {-1, 21, 21, 22, 4},
        {1, 85, 21, 22, -4},
        {0, 49, 23, 30, 6},
    };
    for(size_t i = 0; i < COUNT_OF(boxes); i++) {
        const int32_t offset = boxes[i].offset;
        if((size_t)(offset < 0 ? -offset : offset) >= items_count) continue;
        const size_t index = (position + items_count * 2 + offset) % items_count;
        draw_box_3d(canvas, boxes[i].x, boxes[i].y, boxes[i].size, boxes[i].depth);
        helpers->centered_icon(
            canvas,
            helpers->get_item(model, index),
            boxes[i].x,
            boxes[i].y,
            boxes[i].size,
            boxes[i].size);
    }
    canvas_draw_frame(canvas, 50, 24, 28, 28);

    // Name on a sign above the boxes
    canvas_set_font(canvas, FontPrimary);
    helpers->get_name(helpers->get_item(model, position), name, false);
    elements_scrollable_text_line_centered(
        canvas, 64, 11, 124, name, helpers->scroll_counter(model, true), false, true);

    furi_string_free(name);
}

static void menu_style_3d_input(
    const InputEvent* event,
    MenuModel* model,
    const MenuStyleHelpers* helpers) {
    const size_t count = helpers->items_count(model);
    if(count == 0) return;

    size_t position = helpers->get_position(model);
    switch(event->key) {
    case InputKeyUp:
    case InputKeyLeft:
        position = position > 0 ? position - 1 : count - 1;
        break;
    case InputKeyDown:
    case InputKeyRight:
        position = position < count - 1 ? position + 1 : 0;
        break;
    default:
        break;
    }

    helpers->set_position(model, position);
}

static const MenuStylePlugin menu_style_3d_plugin = {
    .draw = menu_style_3d_draw,
    .input = menu_style_3d_input,
};

static const FlipperAppPluginDescriptor menu_style_3d_descriptor = {
    .appid = MENU_STYLE_PLUGIN_APP_ID,
    .ep_api_version = MENU_STYLE_PLUGIN_API_VERSION,
    .entry_point = &menu_style_3d_plugin,
};

const FlipperAppPluginDescriptor* menu_style_3d_ep(void) {
    return &menu_style_3d_descriptor;
}
