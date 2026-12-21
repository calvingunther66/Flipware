#pragma once

#include "stream.h"

#define RECORD_STORAGE "storage"

typedef struct Storage Storage;

typedef enum {
    FSAM_READ = (1 << 0),
    FSAM_WRITE = (1 << 1),
} FS_AccessMode;

typedef enum {
    FSOM_OPEN_EXISTING = 1,
    FSOM_OPEN_ALWAYS = 2,
    FSOM_OPEN_APPEND = 4,
} FS_OpenMode;

void* furi_record_open(const char* name);
void furi_record_close(const char* name);

Stream* buffered_file_stream_alloc(Storage* storage);
bool buffered_file_stream_open(
    Stream* stream,
    const char* path,
    FS_AccessMode access_mode,
    FS_OpenMode open_mode);
bool buffered_file_stream_close(Stream* stream);
