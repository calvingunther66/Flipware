#include "view_i.h"

static void view_scroll_timer_callback(void* context) {
    furi_assert(context);
    ViewScrollTimer* scroll = context;
    uint8_t* model = view_get_model(scroll->view);
    bool rearm = scroll->active && *(bool*)(model + scroll->needed_offset);
    if(rearm) {
        (*(size_t*)(model + scroll->counter_offset))++;
    }
    view_commit_model(scroll->view, rearm);
    if(rearm) {
        furi_timer_start(scroll->timer, VIEW_SCROLL_INTERVAL);
    }
}

__attribute__((noinline)) void view_scroll_timer_init(
    ViewScrollTimer* scroll,
    View* view,
    uint16_t counter_offset,
    uint16_t needed_offset) {
    furi_assert(scroll && view);
    scroll->view = view;
    scroll->counter_offset = counter_offset;
    scroll->needed_offset = needed_offset;
    scroll->active = false;
    scroll->timer = furi_timer_alloc(view_scroll_timer_callback, FuriTimerTypeOnce, scroll);
}

void view_scroll_timer_deinit(ViewScrollTimer* scroll) {
    furi_assert(scroll);
    furi_timer_stop(scroll->timer);
    furi_timer_free(scroll->timer);
}

void view_scroll_timer_arm(ViewScrollTimer* scroll) {
    furi_assert(scroll);
    if(scroll->active) {
        furi_timer_start(scroll->timer, VIEW_SCROLL_INTERVAL);
    }
}

void view_scroll_timer_enter(ViewScrollTimer* scroll) {
    furi_assert(scroll);
    scroll->active = true;
    uint8_t* model = view_get_model(scroll->view);
    *(size_t*)(model + scroll->counter_offset) = 0;
    view_commit_model(scroll->view, true);
    furi_timer_start(scroll->timer, VIEW_SCROLL_INTERVAL);
}

void view_scroll_timer_exit(ViewScrollTimer* scroll) {
    furi_assert(scroll);
    scroll->active = false;
    furi_timer_stop(scroll->timer);
}
