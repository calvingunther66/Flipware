#pragma once

#include <assets_icons.h>
#include <gui/view.h>

typedef struct Widget Widget;
typedef void (*ButtonCallback)(GuiButtonType result, InputType type, void* context);

void widget_reset(Widget* widget);
void widget_add_text_scroll_element(
    Widget* widget,
    uint8_t x,
    uint8_t y,
    uint8_t width,
    uint8_t height,
    const char* text);
void widget_add_button_element(
    Widget* widget,
    GuiButtonType button_type,
    const char* text,
    ButtonCallback callback,
    void* context);
void widget_add_string_element(
    Widget* widget,
    uint8_t x,
    uint8_t y,
    Align horizontal,
    Align vertical,
    Font font,
    const char* text);
void widget_add_string_multiline_element(
    Widget* widget,
    uint8_t x,
    uint8_t y,
    Align horizontal,
    Align vertical,
    Font font,
    const char* text);
void widget_add_icon_element(Widget* widget, uint8_t x, uint8_t y, const Icon* icon);
