#pragma once

#include <furi.h>
#include <stdbool.h>
#include <stdint.h>

typedef struct FlipperFormat FlipperFormat;

FlipperFormat* flipper_format_string_alloc(void);
void flipper_format_free(FlipperFormat* flipper_format);
bool flipper_format_rewind(FlipperFormat* flipper_format);
bool flipper_format_read_string(
    FlipperFormat* flipper_format,
    const char* key,
    FuriString* data);
bool flipper_format_read_hex(
    FlipperFormat* flipper_format,
    const char* key,
    uint8_t* data,
    const uint32_t data_size);
