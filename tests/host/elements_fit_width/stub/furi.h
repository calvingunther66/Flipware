#pragma once
#include_next <furi.h>

#ifndef FURI_DEPRECATED
#define FURI_DEPRECATED
#endif

#ifndef FURI_SWAP
#define FURI_SWAP(a, b)         \
    do {                        \
        __typeof__(a) _t = (a); \
        (a) = (b);              \
        (b) = _t;               \
    } while(0)
#endif

typedef struct FuriMutex FuriMutex;
typedef struct FuriTimer FuriTimer;

typedef enum {
    FuriMutexTypeNormal,
    FuriMutexTypeRecursive,
} FuriMutexType;

typedef enum {
    FuriStatusOk = 0,
} FuriStatus;

#define FuriWaitForever 0xFFFFFFFFU

FuriMutex* furi_mutex_alloc(FuriMutexType type);
void furi_mutex_free(FuriMutex* instance);
FuriStatus furi_mutex_acquire(FuriMutex* instance, uint32_t timeout);
FuriStatus furi_mutex_release(FuriMutex* instance);
