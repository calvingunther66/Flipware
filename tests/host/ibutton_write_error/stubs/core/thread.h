#pragma once

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

typedef struct FuriThread FuriThread;
typedef int32_t (*FuriThreadCallback)(void* context);

FuriThread* furi_thread_alloc_ex(
    const char* name,
    uint32_t stack_size,
    FuriThreadCallback callback,
    void* context);
void furi_thread_free(FuriThread* thread);
void furi_thread_start(FuriThread* thread);
void furi_thread_join(FuriThread* thread);
