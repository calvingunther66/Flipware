#pragma once
/* Host stub: archive_browser_view.h includes gui/view_i.h (since #284) for
 * ViewScrollTimer. Only the type is needed here. */
#include <gui/view.h>
#include <furi.h>

typedef struct {
    View* view;
    FuriTimer* timer;
    uint16_t counter_offset;
    uint16_t needed_offset;
    bool active;
} ViewScrollTimer;
