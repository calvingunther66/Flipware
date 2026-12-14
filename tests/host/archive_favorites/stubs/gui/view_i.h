#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <gui/view.h>

typedef struct {
    View* view;
    FuriTimer* timer;
    uint16_t counter_offset;
    uint16_t needed_offset;
    bool active;
} ViewScrollTimer;
