// Test stub for <gui/canvas.h> used by text_box.c host tests.
#pragma once

#include <gui/view.h>

void canvas_clear(Canvas* canvas);
void canvas_set_font(Canvas* canvas, Font font);
size_t canvas_glyph_width(Canvas* canvas, uint16_t symbol);
size_t canvas_current_font_height(const Canvas* canvas);
