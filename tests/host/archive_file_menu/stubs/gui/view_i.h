#pragma once
#include <gui/view.h>
#include <furi.h>

typedef struct {
    View* view;
    FuriTimer* timer;
    uint16_t counter_offset;
    uint16_t needed_offset;
    bool active;
} ViewScrollTimer;

void view_scroll_timer_arm(ViewScrollTimer* scroll);
