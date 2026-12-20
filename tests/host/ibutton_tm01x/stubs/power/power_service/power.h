#pragma once

#include <stdbool.h>

#define RECORD_POWER "power"

typedef struct Power Power;

void power_enable_otg(Power* power, bool enable);
