#pragma once
#include_next <furi.h>
#include <core/record.h>
#include <math.h>

enum {
    FuriSignalExit = 0,
};

typedef struct FuriPubSub FuriPubSub;

void furi_delay_tick(uint32_t ticks);
