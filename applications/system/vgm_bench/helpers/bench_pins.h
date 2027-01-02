#pragma once
#include "bench_link.h"

#include <stdint.h>

// The module's GPIO numbers by channel. The last three also drive its LED.
extern const uint8_t bench_pins[BENCH_CHANNELS];
extern const char* const bench_pin_names[BENCH_CHANNELS];
