#pragma once

#include <gui/view.h>

typedef struct ViewStack ViewStack;
typedef struct ViewDispatcher ViewDispatcher;
typedef struct Gui Gui;

View* view_stack_get_view(ViewStack* view_stack);
void view_stack_add_view(ViewStack* view_stack, View* view);
void view_stack_remove_view(ViewStack* view_stack, View* view);

void view_dispatcher_send_custom_event(ViewDispatcher* view_dispatcher, uint32_t event);
void view_dispatcher_switch_to_view(ViewDispatcher* view_dispatcher, uint32_t view_id);
