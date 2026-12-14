#pragma once
#include <furi.h>
#include <gui/icon.h>
#include <gui/icon_i.h>

struct IconAnimation {
    const Icon* icon;
    bool running;
};

IconAnimation* icon_animation_alloc(const Icon* icon);
void icon_animation_free(IconAnimation* instance);
void icon_animation_start(IconAnimation* instance);
void icon_animation_stop(IconAnimation* instance);
