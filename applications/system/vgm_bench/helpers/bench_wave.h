#pragma once
/*
 * What the waveform view draws and measures.
 */
#include "bench_capture.h"

#define BENCH_WAVE_WIDTH 128

// Zoom n: 2^n samples a pixel, or 2^-n pixels a sample when it is negative.
#define BENCH_ZOOM_MIN (-4)
#define BENCH_ZOOM_MAX 26

// A pixel of a channel: has it been high, and has it been low? Neither means
// that the pixel is outside of the capture.
typedef struct {
    uint16_t high[BENCH_WAVE_WIDTH];
    uint16_t low[BENCH_WAVE_WIDTH];
} BenchWave;

// left is the sample at the first pixel and may be before the capture.
void bench_wave_render(const BenchCapture* capture, int64_t left, int8_t zoom, BenchWave* wave);
// The zoom at which the whole capture fits
int8_t bench_wave_fit(uint32_t samples);
int64_t bench_wave_samples(uint32_t pixels, int8_t zoom);

typedef struct {
    uint32_t start; // a rising edge
    uint32_t high; // samples until it falls
    uint32_t period; // samples until it rises again
} BenchPeriod;

// The period of a channel that a sample is in, or else the nearest after it.
bool bench_wave_measure(
    const BenchCapture* capture,
    uint8_t channel,
    uint32_t sample,
    BenchPeriod* period);

// The next place after (or before) a sample where the channel changes
bool bench_wave_edge(
    const BenchCapture* capture,
    uint8_t channel,
    uint32_t sample,
    bool forward,
    uint32_t* edge);

// "12.35 us", "-1.5 ms"
void bench_format_time(char* text, size_t size, int64_t samples, uint32_t rate);
// "9.6 kHz"
void bench_format_rate(char* text, size_t size, uint32_t hertz);
