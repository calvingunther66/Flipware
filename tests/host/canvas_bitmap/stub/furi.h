#pragma once

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#define furi_check(x)   assert(x)
#define furi_assert(x)  assert(x)
#define furi_crash(...) abort()
#define FURI_SWAP(a, b)           \
    do {                          \
        __typeof__(a) _tmp = (a); \
        (a) = (b);                \
        (b) = _tmp;               \
    } while(0)

typedef struct FuriMutex FuriMutex;
typedef struct FuriTimer FuriTimer;
typedef enum {
    FuriMutexTypeNormal,
} FuriMutexType;
typedef enum {
    FuriStatusOk = 0,
} FuriStatus;

#define FuriWaitForever 0xFFFFFFFFu

static inline FuriMutex* furi_mutex_alloc(FuriMutexType type) {
    (void)type;
    return (FuriMutex*)1;
}
static inline void furi_mutex_free(FuriMutex* mutex) {
    (void)mutex;
}
static inline FuriStatus furi_mutex_acquire(FuriMutex* mutex, uint32_t timeout) {
    (void)mutex;
    (void)timeout;
    return FuriStatusOk;
}
static inline FuriStatus furi_mutex_release(FuriMutex* mutex) {
    (void)mutex;
    return FuriStatusOk;
}
