#pragma once
#include <stdbool.h>
#include <furi.h>
#include <assets_icons.h>
#include <gui/gui_i.h>

void* view_get_model(View* view);
void view_commit_model(View* view, bool update);

#define with_view_model(view, type, code, update) \
    {                                             \
        type = view_get_model(view);              \
        {code};                                   \
        view_commit_model(view, update);          \
    }
