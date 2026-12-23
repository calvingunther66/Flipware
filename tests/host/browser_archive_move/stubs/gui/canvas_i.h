#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <assets_icons.h>

typedef struct Canvas Canvas;

typedef enum {
    ColorWhite = 0x00,
    ColorBlack = 0x01,
} Color;

typedef enum {
    AlignLeft,
    AlignRight,
    AlignTop,
    AlignBottom,
    AlignCenter,
} Align;

static inline void canvas_set_color(Canvas* canvas, Color color) {
    (void)canvas;
    (void)color;
}
static inline void canvas_draw_box(Canvas* canvas, int32_t x, int32_t y, size_t w, size_t h) {
    (void)canvas;
    (void)x;
    (void)y;
    (void)w;
    (void)h;
}
static inline void canvas_draw_dot(Canvas* canvas, int32_t x, int32_t y) {
    (void)canvas;
    (void)x;
    (void)y;
}
static inline void canvas_draw_icon(Canvas* canvas, int32_t x, int32_t y, const Icon* icon) {
    (void)canvas;
    (void)x;
    (void)y;
    (void)icon;
}
static inline void canvas_draw_bitmap(
    Canvas* canvas,
    int32_t x,
    int32_t y,
    size_t w,
    size_t h,
    const uint8_t* data) {
    (void)canvas;
    (void)x;
    (void)y;
    (void)w;
    (void)h;
    (void)data;
}
static inline void canvas_reset_scroll_overflow(Canvas* canvas) {
    (void)canvas;
}
static inline bool canvas_has_scroll_overflow(Canvas* canvas) {
    (void)canvas;
    return false;
}
static inline size_t canvas_width(Canvas* canvas) {
    (void)canvas;
    return 128;
}
static inline size_t canvas_height(Canvas* canvas) {
    (void)canvas;
    return 64;
}
static inline void canvas_draw_str_aligned(
    Canvas* canvas,
    int32_t x,
    int32_t y,
    Align horizontal,
    Align vertical,
    const char* str) {
    (void)canvas;
    (void)x;
    (void)y;
    (void)horizontal;
    (void)vertical;
    (void)str;
}
