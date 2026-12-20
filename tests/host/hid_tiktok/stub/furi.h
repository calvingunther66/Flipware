#pragma once

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define UNUSED(x) ((void)(x))

#define furi_assert(x) assert(x)
#define furi_check(x)  assert(x)

#define FuriWaitForever 0xFFFFFFFFU

typedef enum {
    FuriStatusOk = 0,
    FuriStatusError = -1,
} FuriStatus;

typedef enum {
    FuriTimerTypeOnce = 0,
    FuriTimerTypePeriodic = 1,
} FuriTimerType;

typedef void (*FuriTimerCallback)(void* context);
typedef struct FuriTimer FuriTimer;

typedef enum {
    FuriMutexTypeNormal = 0,
    FuriMutexTypeRecursive = 1,
} FuriMutexType;

typedef struct FuriMutex FuriMutex;
typedef struct FuriString FuriString;

FuriTimer* furi_timer_alloc(FuriTimerCallback func, FuriTimerType type, void* context);
void furi_timer_free(FuriTimer* instance);
FuriStatus furi_timer_start(FuriTimer* instance, uint32_t ticks);
FuriStatus furi_timer_stop(FuriTimer* instance);

FuriMutex* furi_mutex_alloc(FuriMutexType type);
void furi_mutex_free(FuriMutex* instance);
FuriStatus furi_mutex_acquire(FuriMutex* instance, uint32_t timeout);
FuriStatus furi_mutex_release(FuriMutex* instance);

uint32_t furi_ms_to_ticks(uint32_t milliseconds);
