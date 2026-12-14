#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include <gui/canvas.h>
#include <core/string.h>

void elements_scrollable_text_line(
    Canvas* canvas,
    uint8_t x,
    uint8_t y,
    uint8_t width,
    FuriString* string,
    size_t scroll,
    bool ellipsis);
void elements_frame(Canvas* canvas, uint8_t x, uint8_t y, uint8_t width, uint8_t height);
void elements_scrollbar(Canvas* canvas, size_t pos, size_t total);
