#pragma once

#include <stddef.h>
#include <stdint.h>

typedef struct CompressIcon CompressIcon;

static inline CompressIcon* compress_icon_alloc(size_t size) {
    (void)size;
    return NULL;
}
static inline void compress_icon_free(CompressIcon* instance) {
    (void)instance;
}
static inline void
    compress_icon_decode(CompressIcon* instance, const uint8_t* icon_data, uint8_t** decoded_buff) {
    (void)instance;
    *decoded_buff = (uint8_t*)icon_data;
}
