#pragma once
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define UNUSED(x)          ((void)(x))
#define FURI_LOG_I(t, ...) ((void)(t))
#define FURI_LOG_W(t, ...) ((void)(t))
#define FURI_LOG_E(t, ...) ((void)(t))
#define furi_check(cond)   assert(cond)
#define furi_assert(cond)  assert(cond)

typedef enum {
    FuriStatusOk = 0,
    FuriStatusError = -1,
} FuriStatus;

typedef enum {
    FuriMutexTypeNormal = 0,
} FuriMutexType;

#define FuriWaitForever 0xFFFFFFFFu

typedef struct FuriMutex FuriMutex;
typedef struct FuriThread FuriThread;
typedef struct FuriMessageQueue FuriMessageQueue;
typedef struct FuriPubSub FuriPubSub;
typedef struct FuriString FuriString;
typedef int32_t (*FuriThreadCallback)(void* context);

FuriMutex* furi_mutex_alloc(FuriMutexType type);
void furi_mutex_free(FuriMutex* mutex);
FuriStatus furi_mutex_acquire(FuriMutex* mutex, uint32_t timeout);
FuriStatus furi_mutex_release(FuriMutex* mutex);

FuriThread* furi_thread_alloc_ex(
    const char* name,
    uint32_t stack_size,
    FuriThreadCallback callback,
    void* context);
void furi_thread_start(FuriThread* thread);
void furi_thread_join(FuriThread* thread);
void furi_thread_free(FuriThread* thread);

void* furi_record_open(const char* name);
void furi_record_close(const char* name);
void furi_delay_ms(uint32_t ms);
uint32_t furi_get_tick(void);
uint32_t furi_ms_to_ticks(uint32_t ms);

FuriMessageQueue* furi_message_queue_alloc(uint32_t msg_count, uint32_t msg_size);
void furi_message_queue_free(FuriMessageQueue* q);
FuriStatus furi_message_queue_put(FuriMessageQueue* q, const void* msg, uint32_t timeout);
FuriStatus furi_message_queue_get(FuriMessageQueue* q, void* msg, uint32_t timeout);

FuriString* furi_string_alloc_set_str(const char* cstr);
void furi_string_free(FuriString* str);
const char* furi_string_get_cstr(const FuriString* str);
size_t furi_string_size(const FuriString* str);

#ifndef __APPLE__
static inline size_t strlcpy(char* dst, const char* src, size_t size) {
    size_t len = strlen(src);
    if(size > 0) {
        size_t copy = len >= size ? size - 1 : len;
        memcpy(dst, src, copy);
        dst[copy] = '\0';
    }
    return len;
}
#endif
