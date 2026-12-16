#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <limits.h>

typedef struct {
    uint8_t hour;
    uint8_t minute;
    uint8_t second;
    uint8_t day;
    uint8_t month;
    uint16_t year;
    uint8_t weekday;
} DateTime;

typedef enum {
    FuriHalRtcFlagStorageFormatInternal = 1,
} FuriHalRtcFlag;

typedef enum {
    FuriHalRtcBootModeNormal = 0,
    FuriHalRtcBootModePreUpdate = 1,
    FuriHalRtcBootModeUpdate = 2,
    FuriHalRtcBootModePostUpdate = 3,
} FuriHalRtcBootMode;

typedef enum {
    FuriHalRtcRegisterUpdateFolderFSIndex = 0,
} FuriHalRtcRegister;

typedef void (
    *FuriHalInfoValueCallback)(const char* key, const char* value, bool last, void* context);

void furi_hal_rtc_get_datetime(DateTime* datetime);
void furi_hal_rtc_set_datetime(DateTime* datetime);
void furi_hal_rtc_reset_registers(void);
void furi_hal_rtc_set_flag(FuriHalRtcFlag flag);
void furi_hal_rtc_set_boot_mode(FuriHalRtcBootMode mode);
FuriHalRtcBootMode furi_hal_rtc_get_boot_mode(void);
uint32_t furi_hal_rtc_get_register(FuriHalRtcRegister reg);
void furi_hal_rtc_set_register(FuriHalRtcRegister reg, uint32_t value);
uint8_t furi_hal_version_get_hw_target(void);
void furi_hal_info_get(FuriHalInfoValueCallback out, char sep, void* context);
void furi_hal_power_info_get(FuriHalInfoValueCallback out, char sep, void* context);
void furi_hal_power_debug_get(FuriHalInfoValueCallback out, void* context);
