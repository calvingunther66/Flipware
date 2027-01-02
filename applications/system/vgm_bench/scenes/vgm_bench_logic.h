#pragma once
// What the setup of the logic analyzer offers
#include <stdint.h>

#define BENCH_LOGIC_PINS    6
#define BENCH_LOGIC_RATES   17
#define BENCH_LOGIC_LENGTHS 8
#define BENCH_LOGIC_BEFORE  4

typedef struct {
    const char* name;
    uint16_t channels;
} BenchPins;

extern const BenchPins bench_logic_pins[BENCH_LOGIC_PINS];
extern const uint32_t bench_logic_rates[BENCH_LOGIC_RATES];
extern const uint32_t bench_logic_lengths[BENCH_LOGIC_LENGTHS];
extern const uint8_t bench_logic_before[BENCH_LOGIC_BEFORE]; // percent
