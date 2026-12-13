#pragma once
#include <stddef.h>
#include <stdint.h>
#include <gui/icon_animation.h>

typedef struct Canvas Canvas;
typedef enum {
    CanvasOrientationHorizontal,
    CanvasOrientationHorizontalFlip,
    CanvasOrientationVertical,
    CanvasOrientationVerticalFlip,
} CanvasOrientation;

typedef enum {
    FontPrimary,
    FontSecondary,
} Font;

void canvas_clear(Canvas* canvas);
void canvas_set_font(Canvas* canvas, Font font);
void canvas_draw_str(Canvas* canvas, int32_t x, int32_t y, const char* str);
void canvas_set_orientation(Canvas* canvas, CanvasOrientation orientation);
void canvas_draw_icon_animation(Canvas* canvas, int32_t x, int32_t y, IconAnimation* icon);
void canvas_draw_icon_animation_ex(
    Canvas* canvas,
    int32_t x,
    int32_t y,
    size_t width_scale,
    size_t height_scale,
    IconAnimation* icon);
