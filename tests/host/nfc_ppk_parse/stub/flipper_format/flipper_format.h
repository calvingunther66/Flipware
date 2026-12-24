#pragma once

#include <furi/core/string.h>
#include <stdbool.h>
#include <storage/storage.h>

typedef struct FlipperFormat FlipperFormat;

FlipperFormat* flipper_format_file_alloc(Storage* storage);
void flipper_format_free(FlipperFormat* flipper_format);
bool flipper_format_file_open_existing(FlipperFormat* flipper_format, const char* path);
bool flipper_format_read_string(FlipperFormat* flipper_format, const char* key, FuriString* data);
bool flipper_format_rewind(FlipperFormat* flipper_format);
