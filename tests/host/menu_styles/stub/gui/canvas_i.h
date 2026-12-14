#pragma once
#include <stdbool.h>
#include <gui/canvas.h>

static inline void canvas_reset_scroll_overflow(Canvas* canvas) {
    (void)canvas;
}

static inline bool canvas_has_scroll_overflow(const Canvas* canvas) {
    (void)canvas;
    return false;
}
