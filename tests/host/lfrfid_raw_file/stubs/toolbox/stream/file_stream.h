#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <storage/storage.h>

typedef struct Stream Stream;

typedef enum {
    StreamOffsetFromCurrent,
    StreamOffsetFromStart,
    StreamOffsetFromEnd,
} StreamOffset;

Stream* file_stream_alloc(Storage* storage);
void stream_free(Stream* stream);
bool file_stream_open(
    Stream* stream,
    const char* path,
    FS_AccessMode access_mode,
    FS_OpenMode open_mode);
size_t stream_read(Stream* stream, uint8_t* data, size_t size);
size_t stream_write(Stream* stream, const uint8_t* data, size_t size);
bool stream_eof(Stream* stream);
bool stream_seek(Stream* stream, int32_t offset, StreamOffset offset_type);
