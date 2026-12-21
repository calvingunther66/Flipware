#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <core/string.h>
#include <storage/storage.h>

typedef struct FlipperFormat FlipperFormat;

FlipperFormat* flipper_format_buffered_file_alloc(Storage* storage);
void flipper_format_free(FlipperFormat* flipper_format);
void flipper_format_set_strict_mode(FlipperFormat* flipper_format, bool strict_mode);
bool flipper_format_buffered_file_open_existing(FlipperFormat* flipper_format, const char* path);
bool flipper_format_read_header(
    FlipperFormat* flipper_format,
    FuriString* filetype,
    uint32_t* version);
bool flipper_format_read_string(FlipperFormat* flipper_format, const char* key, FuriString* data);
bool flipper_format_read_uint32(
    FlipperFormat* flipper_format,
    const char* key,
    uint32_t* data,
    const uint32_t data_size);
bool flipper_format_read_int32(
    FlipperFormat* flipper_format,
    const char* key,
    int32_t* data,
    const uint32_t data_size);
bool flipper_format_get_value_count(
    FlipperFormat* flipper_format,
    const char* key,
    uint32_t* count);
