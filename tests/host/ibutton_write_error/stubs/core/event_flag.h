#pragma once

#include <stdint.h>

#define FuriFlagWaitAny 0x00000000U

typedef struct FuriEventFlag FuriEventFlag;

FuriEventFlag* furi_event_flag_alloc(void);
void furi_event_flag_free(FuriEventFlag* instance);
uint32_t furi_event_flag_set(FuriEventFlag* instance, uint32_t flags);
uint32_t furi_event_flag_wait(
    FuriEventFlag* instance,
    uint32_t flags,
    uint32_t options,
    uint32_t timeout);
