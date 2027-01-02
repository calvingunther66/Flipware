#pragma once
/*
 * A logic capture as it comes from the module: runs of samples that have the
 * same value. Kept packed, in the parts that it came in.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define BENCH_CAPTURE_PARTS_MAX 48

typedef struct {
    uint8_t* data;
    uint16_t size;
    uint32_t start; // its first sample
} BenchCapturePart;

typedef struct {
    BenchCapturePart parts[BENCH_CAPTURE_PARTS_MAX];
    uint8_t part_count;
    uint32_t bytes;
    uint32_t samples;
    uint32_t rate; // samples per second
    uint32_t trigger; // the sample it is at
    uint16_t channels;
} BenchCapture;

typedef struct {
    uint32_t start;
    uint32_t count;
    uint16_t value; // bit n = channel n
} BenchSpan;

typedef struct {
    const BenchCapture* capture;
    uint8_t part;
    uint16_t at;
    uint32_t next; // the sample that the next span starts at
} BenchReader;

void bench_capture_clear(BenchCapture* capture);
// Copies runs in link format. False, with nothing kept, when they are not valid
// or there are too many parts.
bool bench_capture_append(BenchCapture* capture, const uint8_t* data, size_t size);

// The next span will be the one that has the sample.
void bench_reader_seek(BenchReader* reader, const BenchCapture* capture, uint32_t sample);
bool bench_reader_next(BenchReader* reader, BenchSpan* span);
