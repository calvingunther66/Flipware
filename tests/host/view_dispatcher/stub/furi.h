#pragma once

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <core/check.h>
#include <core/common_defines.h>
#include <core/log.h>
#include <core/memmgr.h>
#include <core/string.h>

#ifndef FURI_DEPRECATED
#define FURI_DEPRECATED __attribute__((deprecated))
#endif

#define FuriWaitForever 0xFFFFFFFFU

typedef enum {
    FuriStatusOk = 0,
    FuriStatusError = -1,
    FuriStatusErrorTimeout = -2,
} FuriStatus;

typedef struct FuriEventLoop FuriEventLoop;
typedef void FuriEventLoopObject;
typedef struct FuriMessageQueue FuriMessageQueue;
typedef struct FuriMutex FuriMutex;
typedef struct FuriTimer FuriTimer;
typedef struct FuriPubSub FuriPubSub;
typedef struct FuriPubSubSubscription FuriPubSubSubscription;
typedef void* FuriThreadId;

typedef enum {
    FuriEventLoopEventIn = (1 << 0),
    FuriEventLoopEventOut = (1 << 1),
} FuriEventLoopEvent;

typedef void (*FuriEventLoopEventCallback)(FuriEventLoopObject* object, void* context);
typedef void (*FuriEventLoopTickCallback)(void* context);

FuriEventLoop* furi_event_loop_alloc(void);
void furi_event_loop_free(FuriEventLoop* instance);
void furi_event_loop_run(FuriEventLoop* instance);
void furi_event_loop_stop(FuriEventLoop* instance);
void furi_event_loop_tick_set(
    FuriEventLoop* instance,
    uint32_t interval,
    FuriEventLoopTickCallback callback,
    void* context);
void furi_event_loop_subscribe_message_queue(
    FuriEventLoop* instance,
    FuriMessageQueue* queue,
    FuriEventLoopEvent event,
    FuriEventLoopEventCallback callback,
    void* context);
void furi_event_loop_unsubscribe(FuriEventLoop* instance, FuriEventLoopObject* object);

FuriMessageQueue* furi_message_queue_alloc(uint32_t msg_count, uint32_t msg_size);
void furi_message_queue_free(FuriMessageQueue* instance);
FuriStatus
    furi_message_queue_put(FuriMessageQueue* instance, const void* msg_ptr, uint32_t timeout);
FuriStatus furi_message_queue_get(FuriMessageQueue* instance, void* msg_ptr, uint32_t timeout);
