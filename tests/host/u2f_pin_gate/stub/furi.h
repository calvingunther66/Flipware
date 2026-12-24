#pragma once

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define UNUSED(x)      ((void)(x))
#define furi_assert(x) assert(x)
#define furi_check(x)  assert(x)

typedef struct FuriTimer FuriTimer;
typedef struct FuriEventFlag FuriEventFlag;

typedef enum {
    FuriTimerTypeOnce = 0,
    FuriTimerTypePeriodic = 1,
} FuriTimerType;

typedef void (*FuriTimerCallback)(void* context);

FuriTimer* furi_timer_alloc(FuriTimerCallback func, FuriTimerType type, void* context);
void furi_timer_start(FuriTimer* timer, uint32_t ticks);
void furi_timer_stop(FuriTimer* timer);
void furi_timer_free(FuriTimer* timer);
uint32_t furi_event_flag_set(FuriEventFlag* ef, uint32_t flags);
