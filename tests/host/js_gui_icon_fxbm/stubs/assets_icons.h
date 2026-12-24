#pragma once

#include <stddef.h>
#include <gui/icon_i.h>

typedef struct Icon Icon;

typedef struct {
    const char* path;
    const Icon* icon;
} IconPath;

static const IconPath ICON_PATHS[] = {
    {.path = NULL, .icon = NULL},
};
#define ICON_PATHS_COUNT (1u)
