#pragma once

#include <gui/view.h>
#include <stdint.h>

typedef struct Submenu Submenu;
typedef void (*SubmenuItemCallback)(void* context, uint32_t index);

void submenu_set_header(Submenu* submenu, const char* header);
void submenu_add_item(
    Submenu* submenu,
    const char* label,
    uint32_t index,
    SubmenuItemCallback callback,
    void* callback_context);
void submenu_reset(Submenu* submenu);
