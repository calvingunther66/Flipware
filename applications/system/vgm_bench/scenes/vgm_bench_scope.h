#pragma once
// What the setup of the scope offers
#include <stdint.h>

#define BENCH_SCOPE_DIVISIONS 12
#define BENCH_SCOPE_RANGES    3

extern const uint32_t bench_scope_divisions[BENCH_SCOPE_DIVISIONS]; // us
extern const uint16_t bench_scope_ranges[BENCH_SCOPE_RANGES]; // readings, 0-4095
