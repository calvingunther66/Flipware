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

#ifndef SRAM_BASE
#define SRAM_BASE (0U)
#endif

typedef struct FuriMessageQueue FuriMessageQueue;
typedef struct FuriEventFlag FuriEventFlag;
typedef struct FuriPubSub FuriPubSub;
typedef struct FuriPubSubSubscription FuriPubSubSubscription;
typedef void* FuriThreadId;

typedef enum {
    FuriStatusOk = 0,
    FuriStatusError = -1,
} FuriStatus;

typedef enum {
    FuriWaitForever = 0xFFFFFFFFU,
} FuriWait;

typedef enum {
    FuriFlagWaitAny = 0x00000000U,
} FuriFlag;

typedef void (*FuriPubSubCallback)(const void* message, void* context);

FuriThreadId furi_thread_get_current_id(void);
FuriStatus
    furi_message_queue_put(FuriMessageQueue* instance, const void* msg_ptr, uint32_t timeout);
FuriEventFlag* furi_event_flag_alloc(void);
void furi_event_flag_free(FuriEventFlag* instance);
uint32_t furi_event_flag_set(FuriEventFlag* instance, uint32_t flags);
uint32_t furi_event_flag_wait(
    FuriEventFlag* instance,
    uint32_t flags,
    uint32_t options,
    uint32_t timeout);
FuriPubSubSubscription*
    furi_pubsub_subscribe(FuriPubSub* pubsub, FuriPubSubCallback callback, void* callback_context);
void furi_pubsub_unsubscribe(FuriPubSub* pubsub, FuriPubSubSubscription* pubsub_subscription);
