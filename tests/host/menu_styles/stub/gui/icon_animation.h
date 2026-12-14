#pragma once
#include <gui/icon_i.h>

typedef struct IconAnimation {
    const Icon* icon;
} IconAnimation;

IconAnimation* icon_animation_alloc(const Icon* icon);
void icon_animation_free(IconAnimation* instance);
void icon_animation_start(IconAnimation* instance);
void icon_animation_stop(IconAnimation* instance);
