#pragma once
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define UNUSED(x)            ((void)(x))
#define MIN(a, b)            ((a) < (b) ? (a) : (b))
#define furi_check(expr)     assert(expr)
#define furi_assert(expr)    assert(expr)
#define FURI_LOG_D(tag, ...) ((void)(tag))
#define FURI_LOG_E(tag, ...) ((void)(tag))

#define FuriWaitForever 0xFFFFFFFFUL

typedef enum {
    FuriStatusOk = 0,
    FuriStatusError = -1,
    FuriStatusErrorTimeout = -2,
    FuriStatusErrorResource = -3,
} FuriStatus;

typedef enum {
    FuriMutexTypeNormal,
} FuriMutexType;

typedef enum {
    FuriFlagWaitAny = 0,
    FuriFlagError = 0x80000000U,
    FuriFlagErrorTimeout = 0xFFFFFFFEU,
} FuriFlag;

typedef enum {
    FuriThreadPriorityLow = 14,
    FuriThreadPriorityNormal = 16,
} FuriThreadPriority;

typedef struct FuriThread FuriThread;
typedef FuriThread* FuriThreadId;
typedef int32_t (*FuriThreadCallback)(void* context);
typedef struct FuriMutex FuriMutex;
typedef struct FuriSemaphore FuriSemaphore;
typedef struct FuriMessageQueue FuriMessageQueue;
typedef struct FuriStreamBuffer FuriStreamBuffer;

FuriThread*
    furi_thread_alloc_ex(const char* name, uint32_t stack, FuriThreadCallback cb, void* ctx);
void furi_thread_free(FuriThread* thread);
void furi_thread_start(FuriThread* thread);
bool furi_thread_join(FuriThread* thread);
void furi_thread_set_priority(FuriThread* thread, FuriThreadPriority priority);
void furi_thread_set_current_priority(FuriThreadPriority priority);
void furi_thread_yield(void);
FuriThreadId furi_thread_get_id(FuriThread* thread);
uint32_t furi_thread_flags_set(FuriThreadId thread_id, uint32_t flags);
uint32_t furi_thread_flags_wait(uint32_t flags, uint32_t options, uint32_t timeout);

FuriMutex* furi_mutex_alloc(FuriMutexType type);
void furi_mutex_free(FuriMutex* mutex);
FuriStatus furi_mutex_acquire(FuriMutex* mutex, uint32_t timeout);
FuriStatus furi_mutex_release(FuriMutex* mutex);

FuriSemaphore* furi_semaphore_alloc(uint32_t max, uint32_t initial);
void furi_semaphore_free(FuriSemaphore* semaphore);
FuriStatus furi_semaphore_acquire(FuriSemaphore* semaphore, uint32_t timeout);
FuriStatus furi_semaphore_release(FuriSemaphore* semaphore);

FuriMessageQueue* furi_message_queue_alloc(uint32_t count, uint32_t size);
void furi_message_queue_free(FuriMessageQueue* queue);
FuriStatus furi_message_queue_put(FuriMessageQueue* queue, const void* message, uint32_t timeout);
FuriStatus furi_message_queue_get(FuriMessageQueue* queue, void* message, uint32_t timeout);

FuriStreamBuffer* furi_stream_buffer_alloc(size_t size, size_t trigger);
void furi_stream_buffer_free(FuriStreamBuffer* buffer);
size_t
    furi_stream_buffer_send(FuriStreamBuffer* buffer, const void* data, size_t size, uint32_t t);
size_t furi_stream_buffer_receive(FuriStreamBuffer* buffer, void* data, size_t size, uint32_t t);

uint32_t furi_get_tick(void);
uint32_t furi_ms_to_ticks(uint32_t ms);
void* furi_record_open(const char* name);
void furi_record_close(const char* name);
size_t memmgr_heap_get_max_free_block(void);
