#pragma once

#include <m-array.h>

struct SubGhzKeystore {
    SubGhzKeyArray_t data;
    const char* mfname;
    uint8_t kl_type;
    // The system and user keystore files (SUBGHZ_KEYSTORE_DIR_NAME and
    // SUBGHZ_KEYSTORE_DIR_USER_NAME) are read on the first
    // `subghz_keystore_get_data` call instead of at start (about 9 KB of RAM)
    bool lazy_load;
};

// Free heap needed before the pending files are read
#define SUBGHZ_KEYSTORE_LAZY_MIN_FREE_HEAP (12 * 1024)
