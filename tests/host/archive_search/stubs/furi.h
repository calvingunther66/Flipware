#pragma once
#include_next <furi.h>

typedef struct FuriThread FuriThread;
typedef struct FuriPubSubSubscription FuriPubSubSubscription;
typedef int32_t (*FuriThreadCallback)(void* context);

uint32_t furi_get_tick(void);
uint32_t furi_ms_to_ticks(uint32_t milliseconds);

FuriThread* furi_thread_alloc_ex(
    const char* name,
    uint32_t stack_size,
    FuriThreadCallback callback,
    void* context);
void furi_thread_start(FuriThread* thread);
