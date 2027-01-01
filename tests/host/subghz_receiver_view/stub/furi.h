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
#include <core/timer.h>

#ifndef READ_BIT
#define READ_BIT(REG, BIT) ((REG) & (BIT))
#endif

typedef struct FuriThread FuriThread;
typedef int32_t (*FuriThreadCallback)(void* context);
typedef struct FuriStreamBuffer FuriStreamBuffer;
typedef struct FuriPubSub FuriPubSub;
typedef struct FuriMutex FuriMutex;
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

#define FuriWaitForever 0xFFFFFFFFU

FuriStatus furi_mutex_acquire(FuriMutex* instance, uint32_t timeout);
FuriStatus furi_mutex_release(FuriMutex* instance);

void* furi_record_open(const char* name);
void furi_record_close(const char* name);
size_t memmgr_get_free_heap(void);
