#pragma once

#include <furi.h>

typedef struct FuriThread FuriThread;

typedef enum {
    FuriThreadPriorityNormal = 0,
    FuriThreadPriorityHighest = 1,
} FuriThreadPriority;

typedef int32_t (*FuriThreadCallback)(void* context);

FuriThread* furi_thread_alloc(void);
void furi_thread_free(FuriThread* thread);
void furi_thread_set_name(FuriThread* thread, const char* name);
void furi_thread_set_context(FuriThread* thread, void* context);
void furi_thread_set_priority(FuriThread* thread, FuriThreadPriority priority);
void furi_thread_set_stack_size(FuriThread* thread, size_t stack_size);
void furi_thread_set_callback(FuriThread* thread, FuriThreadCallback callback);
void furi_thread_start(FuriThread* thread);
bool furi_thread_join(FuriThread* thread);

void furi_delay_ms(uint32_t milliseconds);
