#pragma once
#include <stdbool.h>

typedef struct {
    bool sort_dirs_first;
    bool show_internal_tab;
    bool show_hidden_files;
} MomentumSettings;

extern MomentumSettings momentum_settings;
