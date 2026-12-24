#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <furi/core/string.h>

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
    LocaleDateFormatYMD,
    LocaleDateFormatMDY,
    LocaleDateFormatDMY,
} LocaleDateFormat;

typedef enum {
    LocaleTimeFormat12h,
    LocaleTimeFormat24h,
} LocaleTimeFormat;

LocaleDateFormat locale_get_date_format(void);
LocaleTimeFormat locale_get_time_format(void);
void locale_format_date(
    FuriString* out,
    const DateTime* dt,
    LocaleDateFormat format,
    const char* separator);
void locale_format_time(FuriString* out, const DateTime* dt, LocaleTimeFormat format, bool seconds);
