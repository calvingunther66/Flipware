#pragma once
/*
 * Writes a capture as a VCD file, which PulseView and GTKWave open.
 */
#include "bench_capture.h"

typedef bool (*BenchVcdWrite)(void* context, const char* text, size_t size);

// names has one for each channel. False when write gave up.
bool bench_vcd_write(
    const BenchCapture* capture,
    const char* const* names,
    BenchVcdWrite write,
    void* context);
