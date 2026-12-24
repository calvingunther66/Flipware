#pragma once

#include <gui/view.h>
#include <input/input.h>
#include <stdint.h>

typedef struct ButtonMenu ButtonMenu;
typedef struct ButtonMenuItem ButtonMenuItem;

typedef enum {
    ButtonMenuItemTypeCommon,
    ButtonMenuItemTypeControl,
} ButtonMenuItemType;

typedef void (*ButtonMenuItemCallback)(void* context, int32_t index, InputType type);

View* button_menu_get_view(ButtonMenu* button_menu);
void button_menu_reset(ButtonMenu* button_menu);
void button_menu_set_header(ButtonMenu* button_menu, const char* header);
ButtonMenuItem* button_menu_add_item(
    ButtonMenu* button_menu,
    const char* label,
    int32_t index,
    ButtonMenuItemCallback callback,
    ButtonMenuItemType type,
    void* callback_context);
