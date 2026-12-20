#pragma once
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <stdio.h>
#define UNUSED(x)        ((void)(x))
#define furi_check(expr) assert(expr)
#define FURI_LOG_I(tag, fmt, ...)         \
    do {                                  \
        (void)(tag);                      \
        if(0) printf(fmt, ##__VA_ARGS__); \
    } while(0)
#define FURI_LOG_W(tag, fmt, ...)         \
    do {                                  \
        (void)(tag);                      \
        if(0) printf(fmt, ##__VA_ARGS__); \
    } while(0)
#define FURI_LOG_D(tag, fmt, ...)         \
    do {                                  \
        (void)(tag);                      \
        if(0) printf(fmt, ##__VA_ARGS__); \
    } while(0)

typedef enum {
    FuriMutexTypeNormal = 0,
} FuriMutexType;

typedef enum {
    FuriStatusOk = 0,
} FuriStatus;

typedef enum {
    FuriFlagWaitAny = 0,
} FuriFlag;

#define FuriWaitForever 0xFFFFFFFFUL

typedef struct FuriMutex FuriMutex;
typedef struct FuriEventFlag FuriEventFlag;

FuriMutex* furi_mutex_alloc(FuriMutexType type);
void furi_mutex_free(FuriMutex* mutex);
FuriStatus furi_mutex_acquire(FuriMutex* mutex, uint32_t timeout);
FuriStatus furi_mutex_release(FuriMutex* mutex);

FuriEventFlag* furi_event_flag_alloc(void);
void furi_event_flag_free(FuriEventFlag* instance);
uint32_t furi_event_flag_set(FuriEventFlag* instance, uint32_t flags);
uint32_t furi_event_flag_clear(FuriEventFlag* instance, uint32_t flags);
uint32_t furi_event_flag_wait(
    FuriEventFlag* instance,
    uint32_t flags,
    uint32_t options,
    uint32_t timeout);

uint32_t furi_get_tick(void);
uint32_t furi_ms_to_ticks(uint32_t ms);

void* furi_record_open(const char* name);
void furi_record_close(const char* name);
void furi_record_create(const char* name, void* data);
