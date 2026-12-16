#pragma once

#include_next <furi.h>

typedef struct FuriMutex FuriMutex;

typedef enum {
    FuriMutexTypeNormal = 0,
    FuriMutexTypeRecursive = 1,
} FuriMutexType;

#define FuriWaitForever (0xFFFFFFFFU)

static inline FuriMutex* furi_mutex_alloc(FuriMutexType type) {
    UNUSED(type);
    return (FuriMutex*)malloc(sizeof(int));
}

static inline void furi_mutex_free(FuriMutex* instance) {
    free(instance);
}

static inline int furi_mutex_acquire(FuriMutex* instance, uint32_t timeout) {
    UNUSED(instance);
    UNUSED(timeout);
    return 0;
}

static inline int furi_mutex_release(FuriMutex* instance) {
    UNUSED(instance);
    return 0;
}
