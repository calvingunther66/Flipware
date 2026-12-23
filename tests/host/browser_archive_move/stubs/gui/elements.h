#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <furi.h>
#include <gui/canvas_i.h>

static inline void elements_scrollable_text_line(
    Canvas* canvas,
    uint8_t x,
    uint8_t y,
    uint8_t width,
    FuriString* string,
    size_t scroll,
    bool ellipsis) {
    (void)canvas;
    (void)x;
    (void)y;
    (void)width;
    (void)string;
    (void)scroll;
    (void)ellipsis;
}

static inline void elements_scrollbar_pos(
    Canvas* canvas,
    uint8_t x,
    uint8_t y,
    uint8_t height,
    uint16_t pos,
    uint16_t total) {
    (void)canvas;
    (void)x;
    (void)y;
    (void)height;
    (void)pos;
    (void)total;
}
