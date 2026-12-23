#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <datetime/datetime.h>
#include <furi_hal_spi.h>
#include <furi_hal_subghz.h>

typedef struct FuriHalSerialHandle FuriHalSerialHandle;
typedef struct GpioPin GpioPin;
typedef uint8_t Light;

uint32_t furi_hal_rtc_get_timestamp(void);
void furi_hal_rtc_get_datetime(DateTime* datetime);
