#pragma once

#include <stddef.h>
#include <stdint.h>

typedef struct FuriStreamBuffer FuriStreamBuffer;

FuriStreamBuffer* furi_stream_buffer_alloc(size_t size, size_t trigger_level);
void furi_stream_buffer_free(FuriStreamBuffer* stream_buffer);
size_t furi_stream_buffer_send(
    FuriStreamBuffer* stream_buffer,
    const void* data,
    size_t length,
    uint32_t timeout);
size_t furi_stream_buffer_receive(
    FuriStreamBuffer* stream_buffer,
    void* data,
    size_t length,
    uint32_t timeout);
