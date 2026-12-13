#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <furi.h>
#include <storage/storage.h>

typedef struct FlipperFormat FlipperFormat;

FlipperFormat* flipper_format_file_alloc(Storage* storage);
void flipper_format_free(FlipperFormat* ff);
bool flipper_format_file_open_always(FlipperFormat* ff, const char* path);
bool flipper_format_file_open_existing(FlipperFormat* ff, const char* path);
bool flipper_format_file_close(FlipperFormat* ff);
bool flipper_format_write_header_cstr(FlipperFormat* ff, const char* filetype, uint32_t version);
bool flipper_format_write_uint32(
    FlipperFormat* ff,
    const char* key,
    const uint32_t* data,
    uint32_t size);
bool flipper_format_write_hex(
    FlipperFormat* ff,
    const char* key,
    const uint8_t* data,
    uint32_t size);
bool flipper_format_read_header(FlipperFormat* ff, FuriString* filetype, uint32_t* version);
bool flipper_format_read_uint32(FlipperFormat* ff, const char* key, uint32_t* data, uint32_t size);
bool flipper_format_read_hex(FlipperFormat* ff, const char* key, uint8_t* data, uint32_t size);
