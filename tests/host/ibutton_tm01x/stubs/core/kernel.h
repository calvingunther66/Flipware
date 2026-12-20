#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <core/common_defines.h>

enum {
    FuriWaitForever = 0xFFFFFFFFU,
};

typedef struct {
    int level;
} FuriCriticalSectionInfo;

FuriCriticalSectionInfo furi_critical_enter_mock(void);
void furi_critical_exit_mock(FuriCriticalSectionInfo info);

#ifdef FURI_CRITICAL_ENTER
#undef FURI_CRITICAL_ENTER
#endif
#ifdef FURI_CRITICAL_EXIT
#undef FURI_CRITICAL_EXIT
#endif

#define FURI_CRITICAL_ENTER() \
    FuriCriticalSectionInfo __furi_critical_info = furi_critical_enter_mock()
#define FURI_CRITICAL_EXIT() furi_critical_exit_mock(__furi_critical_info)

void furi_delay_us(uint32_t microseconds);
void furi_delay_ms(uint32_t milliseconds);
uint32_t furi_get_tick(void);
