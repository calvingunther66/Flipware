#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

typedef struct FuriTimer FuriTimer;
typedef void (*FuriTimerCallback)(void* context);

typedef enum {
    FuriTimerTypeOnce = 0,
    FuriTimerTypePeriodic = 1,
} FuriTimerType;

typedef enum {
    FuriStatusOk = 0,
    FuriStatusError = -1,
} FuriStatus;

FuriTimer* furi_timer_alloc(FuriTimerCallback func, FuriTimerType type, void* context);
void furi_timer_free(FuriTimer* instance);
FuriStatus furi_timer_start(FuriTimer* instance, uint32_t ticks);
FuriStatus furi_timer_stop(FuriTimer* instance);
