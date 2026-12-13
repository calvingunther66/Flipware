#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

typedef struct FuriString FuriString;
typedef struct FuriSemaphore FuriSemaphore;
typedef struct FuriTimer FuriTimer;
typedef struct FuriThread FuriThread;
typedef struct FuriMutex FuriMutex;
typedef struct FuriPubSub FuriPubSub;
typedef struct FuriPubSubSubscription FuriPubSubSubscription;
typedef void* FuriThreadId;

#define FuriWaitForever 0xFFFFFFFFUL

FuriString* furi_string_alloc(void);
void furi_string_free(FuriString* str);
const char* furi_string_get_cstr(const FuriString* str);
uint32_t furi_get_tick(void);
uint32_t furi_ms_to_ticks(uint32_t ms);
