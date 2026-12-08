#pragma once

#include <m-array.h>

struct SubGhzKeystore {
    SubGhzKeyArray_t data;
    const char* mfname;
    uint8_t kl_type;
    // Keystore files that are read on the first `subghz_keystore_get_data` call
    // instead of at start (they take about 9 KB of RAM), NULL when not pending.
    const char* lazy_files[2];
};

// Free heap needed before the pending files are read (~9 KB array + 1.5 KB line buffers)
#define SUBGHZ_KEYSTORE_LAZY_MIN_FREE_HEAP (22 * 1024)
