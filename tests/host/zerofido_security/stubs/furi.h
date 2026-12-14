#pragma once

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define UNUSED(x)   ((void)(x))
#define COUNT_OF(x) (sizeof(x) / sizeof((x)[0]))

#define furi_assert(expr) assert(expr)
#define furi_check(expr)  assert(expr)
#define FURI_LOG_I(...)   ((void)0)
#define FURI_LOG_W(...)   ((void)0)
#define FURI_LOG_E(...)   ((void)0)
#define FURI_LOG_D(...)   ((void)0)

#define FuriWaitForever 0xFFFFFFFFU

typedef enum {
    FuriStatusOk = 0,
    FuriStatusErrorTimeout = -2,
} FuriStatus;

typedef struct FuriMutex FuriMutex;
typedef struct FuriSemaphore FuriSemaphore;
typedef struct FuriTimer FuriTimer;
typedef struct FuriThread FuriThread;
typedef void* FuriThreadId;

FuriStatus furi_mutex_acquire(FuriMutex* mutex, uint32_t timeout);
FuriStatus furi_mutex_release(FuriMutex* mutex);
FuriStatus furi_semaphore_acquire(FuriSemaphore* sem, uint32_t timeout);
FuriStatus furi_semaphore_release(FuriSemaphore* sem);
uint32_t furi_get_tick(void);
FuriThreadId furi_thread_get_current_id(void);
