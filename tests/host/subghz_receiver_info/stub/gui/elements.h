#pragma once

#include "view.h"

void elements_multiline_text_aligned(
    Canvas* canvas,
    int32_t x,
    int32_t y,
    Align horizontal,
    Align vertical,
    const char* text);
void elements_button_left(Canvas* canvas, const char* str);
void elements_button_center(Canvas* canvas, const char* str);
void elements_button_right(Canvas* canvas, const char* str);
