#pragma once

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <math.h>
#include <core/check.h>
#include <core/common_defines.h>
#include <core/log.h>
#include <core/memmgr.h>
#include <core/string.h>

#ifndef READ_BIT
#define READ_BIT(REG, BIT) ((REG) & (BIT))
#endif

typedef struct FuriThread FuriThread;
typedef int32_t (*FuriThreadCallback)(void* context);
typedef struct FuriTimer FuriTimer;
typedef struct FuriMutex FuriMutex;
typedef struct FuriStreamBuffer FuriStreamBuffer;
typedef struct FuriPubSub FuriPubSub;
typedef struct FuriEventLoop FuriEventLoop;

#ifndef CLAMP
#define CLAMP(x, upper, lower) (MIN(upper, MAX(x, lower)))
#endif

#ifndef MIN
#define MIN(a, b) (((a) < (b)) ? (a) : (b))
#endif

#ifndef MAX
#define MAX(a, b) (((a) > (b)) ? (a) : (b))
#endif

FuriThread* furi_thread_alloc_ex(
    const char* name,
    uint32_t stack_size,
    FuriThreadCallback callback,
    void* context);
void furi_thread_free(FuriThread* thread);
void furi_thread_start(FuriThread* thread);
bool furi_thread_join(FuriThread* thread);
void furi_delay_ms(uint32_t milliseconds);

void* furi_record_open(const char* name);
void furi_record_close(const char* name);

static inline void* furi_host_zalloc(size_t size) {
    return calloc(1, size);
}

#ifndef malloc
#define malloc(sz) furi_host_zalloc(sz)
#endif
