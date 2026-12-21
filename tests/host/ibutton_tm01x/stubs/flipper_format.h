#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <core/string.h>

typedef struct FlipperFormat FlipperFormat;

bool flipper_format_write_hex(
    FlipperFormat* flipper_format,
    const char* key,
    const uint8_t* data,
    uint32_t data_size);
bool flipper_format_read_hex(
    FlipperFormat* flipper_format,
    const char* key,
    uint8_t* data,
    uint32_t data_size);
