#pragma once
#include "../../shim/furi.h"
#include <core/memmgr_heap.h>

typedef struct FuriThread FuriThread;
typedef int32_t (*FuriThreadCallback)(void* context);

static inline void furi_kernel_lock(void) {
}
static inline void furi_kernel_unlock(void) {
}
static inline void furi_delay_tick(uint32_t ticks) {
    (void)ticks;
}

void* aligned_malloc(size_t size, size_t alignment);
void aligned_free(void* ptr);

static inline FuriThread* furi_thread_alloc_ex(
    const char* name,
    uint32_t stack_size,
    FuriThreadCallback callback,
    void* context) {
    (void)name;
    (void)stack_size;
    (void)callback;
    (void)context;
    return NULL;
}
static inline void furi_thread_join(FuriThread* thread) {
    (void)thread;
}
static inline void furi_thread_free(FuriThread* thread) {
    (void)thread;
}
static inline void* furi_record_open(const char* name) {
    (void)name;
    return NULL;
}
static inline void furi_record_close(const char* name) {
    (void)name;
}
