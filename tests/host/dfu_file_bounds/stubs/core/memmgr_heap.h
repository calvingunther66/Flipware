#pragma once

#include <stddef.h>

static inline size_t memmgr_heap_get_max_free_block(void) {
    return 65536;
}
