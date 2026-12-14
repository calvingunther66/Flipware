#pragma once
#include <stddef.h>
#include <stdint.h>

static inline uint32_t crc32_calc_buffer(uint32_t crc, const void* buffer, size_t size) {
    const uint8_t* p = buffer;
    uint32_t c = ~crc;
    for(size_t i = 0; i < size; i++) {
        c ^= p[i];
        for(int b = 0; b < 8; b++) {
            c = (c >> 1) ^ (0xEDB88320U & (-(c & 1U)));
        }
    }
    return ~c;
}
