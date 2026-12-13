#pragma once
#include <furi.h>
typedef struct FlipperFormat FlipperFormat;
FlipperFormat* flipper_format_string_alloc(void);
void flipper_format_free(FlipperFormat* flipper_format);
bool flipper_format_rewind(FlipperFormat* flipper_format);
bool flipper_format_read_string(FlipperFormat* flipper_format, const char* key, FuriString* data);
