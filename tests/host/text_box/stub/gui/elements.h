// Test stub for <gui/elements.h> used by text_box.c host tests.
#pragma once

#include <gui/canvas.h>

void elements_slightly_rounded_frame(Canvas* canvas, int32_t x, int32_t y, size_t w, size_t h);
void elements_scrollbar(Canvas* canvas, size_t pos, size_t total);
void elements_multiline_text(Canvas* canvas, int32_t x, int32_t y, const char* text);
