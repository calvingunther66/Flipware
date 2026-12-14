#pragma once
#include_next <furi.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifndef FURI_DEPRECATED
#define FURI_DEPRECATED
#endif

#ifndef CLAMP
#define CLAMP(x, upper, lower) (MIN((upper), MAX((x), (lower))))
#endif

#ifndef FURI_SWAP
#define FURI_SWAP(a, b)         \
    do {                        \
        __typeof__(a) _t = (a); \
        (a) = (b);              \
        (b) = _t;               \
    } while(0)
#endif

#ifndef FURI_LOG_W
#define FURI_LOG_W(tag, fmt, ...) ((void)0)
#endif
#ifndef FURI_LOG_D
#define FURI_LOG_D(tag, fmt, ...) ((void)0)
#endif
#ifndef FURI_LOG_I
#define FURI_LOG_I(tag, fmt, ...) ((void)0)
#endif
#ifndef FURI_LOG_E
#define FURI_LOG_E(tag, fmt, ...) ((void)0)
#endif

typedef struct FuriMutex FuriMutex;
typedef struct FuriTimer FuriTimer;
typedef struct FuriThread FuriThread;
typedef void* FuriThreadId;
typedef struct FuriPubSubSubscription FuriPubSubSubscription;

typedef enum {
    FuriMutexTypeNormal,
    FuriMutexTypeRecursive,
} FuriMutexType;

typedef enum {
    FuriStatusOk = 0,
} FuriStatus;

typedef enum {
    FuriTimerTypeOnce = 0,
    FuriTimerTypePeriodic = 1,
} FuriTimerType;

typedef void (*FuriTimerCallback)(void* context);
typedef int32_t (*FuriThreadCallback)(void* context);

#define FuriWaitForever 0xFFFFFFFFU
#define FuriFlagWaitAny 0x00000000U
#define FuriFlagError   0x80000000U

FuriMutex* furi_mutex_alloc(FuriMutexType type);
void furi_mutex_free(FuriMutex* instance);
FuriStatus furi_mutex_acquire(FuriMutex* instance, uint32_t timeout);
FuriStatus furi_mutex_release(FuriMutex* instance);

FuriTimer* furi_timer_alloc(FuriTimerCallback func, FuriTimerType type, void* context);
void furi_timer_free(FuriTimer* instance);
FuriStatus furi_timer_start(FuriTimer* instance, uint32_t ticks);
FuriStatus furi_timer_stop(FuriTimer* instance);

FuriThread* furi_thread_alloc_ex(
    const char* name,
    uint32_t stack_size,
    FuriThreadCallback callback,
    void* context);
void furi_thread_start(FuriThread* thread);
void furi_thread_join(FuriThread* thread);
void furi_thread_free(FuriThread* thread);
FuriThreadId furi_thread_get_id(FuriThread* thread);
uint32_t furi_thread_flags_set(FuriThreadId thread_id, uint32_t flags);
uint32_t furi_thread_flags_wait(uint32_t flags, uint32_t options, uint32_t timeout);

uint32_t furi_kernel_get_tick_frequency(void);
void* furi_record_open(const char* name);
void furi_record_close(const char* name);
