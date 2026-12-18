#pragma once

#include <stddef.h>
#include <gui/icon.h>

typedef struct {
    const Icon* icon;
    const char* path;
} IconPath;

extern const IconPath* test_icon_paths;
extern size_t test_icon_paths_count;

#define ICON_PATHS       test_icon_paths
#define ICON_PATHS_COUNT test_icon_paths_count
