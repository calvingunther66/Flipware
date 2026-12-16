#pragma once
#include <stdbool.h>

#define RECORD_POWER "power"

typedef struct Power Power;

void power_enable_otg(Power* power, bool enable);
void* furi_record_open(const char* name);
void furi_record_close(const char* name);
