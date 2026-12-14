#pragma once

#include <gui/gui.h>
#include <furi/core/string.h>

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
void elements_slightly_rounded_box(
    Canvas* canvas,
    int32_t x,
    int32_t y,
    size_t width,
    size_t height);
void elements_scrollbar_pos(
    Canvas* canvas,
    int32_t x,
    int32_t y,
    int32_t height,
    size_t pos,
    size_t total);
void elements_scrollable_text_line(
    Canvas* canvas,
    int32_t x,
    int32_t y,
    size_t width,
    FuriString* string,
    size_t scroll,
    bool ellipsis);
