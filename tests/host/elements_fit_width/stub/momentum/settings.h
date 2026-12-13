#pragma once
#include <stdbool.h>

typedef struct {
    bool scroll_marquee;
    bool dark_mode;
} MomentumSettings;

extern MomentumSettings momentum_settings;
