#pragma once

#include <stdint.h>

typedef struct Submenu Submenu;
typedef void (*SubmenuItemCallback)(void* context, uint32_t index);

void submenu_reset(Submenu* submenu);
void submenu_set_header(Submenu* submenu, const char* header);
void submenu_add_item(
    Submenu* submenu,
    const char* label,
    uint32_t index,
    SubmenuItemCallback callback,
    void* callback_context);
void submenu_change_item_label(Submenu* submenu, uint32_t index, const char* label);
void submenu_set_selected_item(Submenu* submenu, uint32_t index);
uint32_t submenu_get_selected_item(Submenu* submenu);
