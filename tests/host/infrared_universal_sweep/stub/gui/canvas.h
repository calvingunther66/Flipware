#pragma once

#include <assets_icons.h>
#include <stdint.h>
#include <stddef.h>

typedef struct Canvas Canvas;

typedef enum {
    FontPrimary,
    FontSecondary,
} Font;

typedef enum {
    AlignLeft,
    AlignRight,
    AlignTop,
    AlignBottom,
    AlignCenter,
} Align;

void canvas_set_font(Canvas* canvas, Font font);
void canvas_draw_icon(Canvas* canvas, int32_t x, int32_t y, const Icon* icon);
void canvas_draw_str(Canvas* canvas, int32_t x, int32_t y, const char* str);
