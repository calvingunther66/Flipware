/**
 * @file view_i.h
 * GUI: internal View API
 */

#pragma once

#include "view.h"
#include <furi.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VIEW_SCROLL_INTERVAL (333U)

typedef struct {
    View* view;
    FuriTimer* timer;
    uint16_t counter_offset;
    uint16_t needed_offset;
    bool active;
} ViewScrollTimer;

typedef struct {
    FuriMutex* mutex;
    uint8_t data[];
} ViewModelLocking;

struct View {
    ViewDrawCallback draw_callback;
    ViewInputCallback input_callback;
    ViewCustomCallback custom_callback;

    ViewModelType model_type;
    ViewNavigationCallback previous_callback;
    ViewCallback enter_callback;
    ViewCallback exit_callback;
    ViewOrientation orientation;

    ViewUpdateCallback update_callback;
    void* update_callback_context;

    void* model;
    void* context;

    ViewAsciiCallback ascii_callback;
};

/** Initialize View (for internal use) */
void view_init(View* view);

/** IconAnimation tie callback */
void view_icon_animation_callback(IconAnimation* instance, void* context);

/** Unlock model */
void view_unlock_model(View* view);

/** Draw Callback for View dispatcher */
void view_draw(View* view, Canvas* canvas);

/** Input Callback for View dispatcher */
bool view_input(View* view, InputEvent* event);

/** Ascii Callback for View dispatcher */
bool view_ascii(View* view, AsciiEvent* event);

/** Custom Callback for View dispatcher */
bool view_custom(View* view, uint32_t event);

/** Previous Callback for View dispatcher */
uint32_t view_previous(View* view);

/** Enter Callback for View dispatcher */
void view_enter(View* view);

/** Exit Callback for View dispatcher */
void view_exit(View* view);

/** Initialize a demand-gated one-shot scroll timer bound to a View model */
void view_scroll_timer_init(
    ViewScrollTimer* scroll,
    View* view,
    uint16_t counter_offset,
    uint16_t needed_offset);

/** Free resources owned by a ViewScrollTimer */
void view_scroll_timer_deinit(ViewScrollTimer* scroll);

/** Arm the one-shot scroll timer if the view is currently active */
void view_scroll_timer_arm(ViewScrollTimer* scroll);

/** Reset scroll counter, mark view active, and arm the scroll timer */
void view_scroll_timer_enter(ViewScrollTimer* scroll);

/** Mark view inactive and stop the scroll timer */
void view_scroll_timer_exit(ViewScrollTimer* scroll);

#ifdef __cplusplus
}
#endif
