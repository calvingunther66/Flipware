#pragma once

#include "view.h"
#include <furi.h>

#define VIEW_SCROLL_INTERVAL (333U)

typedef struct {
    View* view;
    FuriTimer* timer;
    uint16_t counter_offset;
    uint16_t needed_offset;
    bool active;
} ViewScrollTimer;

static inline void view_scroll_timer_init(
    ViewScrollTimer* scroll,
    View* view,
    uint16_t counter_offset,
    uint16_t needed_offset) {
    scroll->view = view;
    scroll->counter_offset = counter_offset;
    scroll->needed_offset = needed_offset;
    scroll->active = false;
    scroll->timer = furi_timer_alloc(NULL, FuriTimerTypeOnce, scroll);
}

static inline void view_scroll_timer_deinit(ViewScrollTimer* scroll) {
    furi_timer_stop(scroll->timer);
    furi_timer_free(scroll->timer);
}

static inline void view_scroll_timer_arm(ViewScrollTimer* scroll) {
    if(scroll->active) {
        furi_timer_start(scroll->timer, VIEW_SCROLL_INTERVAL);
    }
}

static inline void view_scroll_timer_enter(ViewScrollTimer* scroll) {
    scroll->active = true;
    furi_timer_start(scroll->timer, VIEW_SCROLL_INTERVAL);
}

static inline void view_scroll_timer_exit(ViewScrollTimer* scroll) {
    scroll->active = false;
    furi_timer_stop(scroll->timer);
}
