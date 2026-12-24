#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct FuriThread FuriThread;
typedef int32_t (*FuriThreadCallback)(void* context);

typedef enum {
    FuriHalInfraredTxPinInternal = 0,
    FuriHalInfraredTxPinExtPA7,
    FuriHalInfraredTxPinMax,
} FuriHalInfraredTxPin;

typedef enum {
    FuriHalRtcLocaleUnitsMetric = 0,
    FuriHalRtcLocaleUnitsImperial,
} FuriHalRtcLocaleUnits;

FuriHalRtcLocaleUnits furi_hal_rtc_get_locale_units(void);
