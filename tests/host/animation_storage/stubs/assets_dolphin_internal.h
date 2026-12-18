#pragma once

#include <stdbool.h>
#include <stddef.h>

struct StorageAnimation {
    const BubbleAnimation* animation;
    StorageAnimationManifestInfo manifest_info;
    bool external;
};

extern const StorageAnimation dolphin_internal[];
extern const size_t dolphin_internal_size;
