#pragma once

#include <gui/canvas.h>
#include <gui/view.h>
#include <input/input.h>
#include <stdint.h>

typedef struct ButtonPanel ButtonPanel;
typedef void (*ButtonItemCallback)(void* context, uint32_t index, InputType type);

View* button_panel_get_view(ButtonPanel* button_panel);
void button_panel_reset(ButtonPanel* button_panel);
void button_panel_reserve(ButtonPanel* button_panel, size_t reserve_x, size_t reserve_y);
void button_panel_add_item(
    ButtonPanel* button_panel,
    uint32_t index,
    uint16_t matrix_place_x,
    uint16_t matrix_place_y,
    uint16_t x,
    uint16_t y,
    const Icon* icon_name,
    const Icon* icon_name_selected,
    ButtonItemCallback callback,
    void* callback_context);
void button_panel_add_icon(ButtonPanel* button_panel, uint16_t x, uint16_t y, const Icon* icon);
void button_panel_add_label(
    ButtonPanel* button_panel,
    uint16_t x,
    uint16_t y,
    Font font,
    const char* label_str);
