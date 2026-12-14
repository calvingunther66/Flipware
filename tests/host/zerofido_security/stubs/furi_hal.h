#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct FuriHalUsbInterface FuriHalUsbInterface;

typedef enum {
    FuriHalRtcFlagDebug = (1 << 0),
    FuriHalRtcFlagStorageFormatInternal = (1 << 1),
    FuriHalRtcFlagLock = (1 << 2),
} FuriHalRtcFlag;

bool furi_hal_rtc_is_flag_set(FuriHalRtcFlag flag);
void test_set_rtc_lock_flag(bool locked);
