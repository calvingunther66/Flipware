#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <furi.h>
#include <storage/storage.h>

typedef struct FlipperFormat FlipperFormat;

FlipperFormat* flipper_format_file_alloc(Storage* storage);
void flipper_format_free(FlipperFormat* flipper_format);
bool flipper_format_file_open_existing(FlipperFormat* flipper_format, const char* filename);
bool flipper_format_file_open_always(FlipperFormat* flipper_format, const char* filename);
bool flipper_format_file_close(FlipperFormat* flipper_format);
bool flipper_format_read_header(
    FlipperFormat* flipper_format,
    FuriString* filetype,
    uint32_t* version);
bool flipper_format_write_header_cstr(
    FlipperFormat* flipper_format,
    const char* filetype,
    const uint32_t version);
bool flipper_format_read_uint32(
    FlipperFormat* flipper_format,
    const char* key,
    uint32_t* data,
    const uint16_t data_size);
bool flipper_format_write_uint32(
    FlipperFormat* flipper_format,
    const char* key,
    const uint32_t* data,
    const uint16_t data_size);
