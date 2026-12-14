#pragma once
#include_next <furi.h>

typedef struct FuriThread FuriThread;
typedef void* FuriThreadId;
typedef int32_t (*FuriThreadCallback)(void* context);

typedef struct FuriTimer FuriTimer;
typedef void (*FuriTimerCallback)(void* context);

typedef enum {
    FuriTimerTypeOnce = 0,
    FuriTimerTypePeriodic = 1,
} FuriTimerType;

#define FuriFlagWaitAny 0x00000000U
#define FuriFlagError   0x80000000U
#define FuriWaitForever 0xFFFFFFFFU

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
uint32_t furi_thread_flags_get(void);
uint32_t furi_thread_flags_clear(uint32_t flags);
uint32_t furi_thread_flags_wait(uint32_t flags, uint32_t options, uint32_t timeout);

FuriTimer* furi_timer_alloc(FuriTimerCallback func, FuriTimerType type, void* context);
void furi_timer_start(FuriTimer* timer, uint32_t ticks);
void furi_timer_stop(FuriTimer* timer);
void furi_timer_free(FuriTimer* timer);
