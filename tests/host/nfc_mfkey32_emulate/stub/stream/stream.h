#pragma once

#include <furi.h>

typedef struct Stream Stream;

bool stream_write_string(Stream* stream, FuriString* string);
void stream_free(Stream* stream);
