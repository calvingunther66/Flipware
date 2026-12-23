#pragma once

#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint8_t hour;
    uint8_t minute;
    uint8_t second;
    uint8_t day;
    uint8_t month;
    uint16_t year;
    uint8_t weekday;
} DateTime;

void furi_hal_rtc_get_datetime(DateTime* datetime);
size_t memmgr_get_free_heap(void);
size_t memmgr_heap_get_max_free_block(void);
void* furi_record_open(const char* name);
void furi_record_close(const char* name);
uint32_t furi_get_tick(void);
