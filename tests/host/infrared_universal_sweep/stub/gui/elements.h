#pragma once

#include <gui/canvas.h>

void elements_bold_rounded_frame(Canvas* canvas, int32_t x, int32_t y, size_t width, size_t height);
void elements_multiline_text_aligned(
    Canvas* canvas,
    uint8_t x,
    uint8_t y,
    Align horizontal,
    Align vertical,
    const char* text);
void elements_progress_bar(Canvas* canvas, int32_t x, int32_t y, size_t width, float progress);
