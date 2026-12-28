#pragma once
/*
 * The interface between VGM Bench and its decoders, which are plugins on the
 * SD card (apps_data/vgm_bench/plugins/bench_*.fal). To add one, copy the
 * shortest (one_wire.c), describe its inputs and settings, and turn the levels
 * into notes.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define BENCH_DECODER_APP_ID      "vgm_bench_decoder"
#define BENCH_DECODER_API_VERSION 1

#define BENCH_DECODER_INPUTS_MAX  4
#define BENCH_DECODER_OPTIONS_MAX 5
#define BENCH_DECODER_NO_CHANNEL  0xFF

// Something found: a byte, a start condition...
typedef struct {
    uint32_t start; // samples
    uint32_t end;
    uint16_t value;
    uint8_t type; // the plugin's own
    uint8_t flags; // the plugin's own, except for:
} BenchNote;

#define BENCH_NOTE_ERROR 0x80 // draw attention to it

typedef struct {
    const char* name;
    bool optional;
} BenchDecoderInput;

typedef struct {
    const char* name;
    const char* const* values;
    uint8_t count;
    uint8_t initial;
} BenchDecoderOption;

typedef struct {
    uint32_t rate; // samples per second
    uint8_t inputs[BENCH_DECODER_INPUTS_MAX]; // channels, or BENCH_DECODER_NO_CHANNEL
    uint8_t options[BENCH_DECODER_OPTIONS_MAX]; // index of the value

    // The capture, as stretches with the same levels (bit n = channel n)
    void* source;
    bool (*next)(void* source, uint32_t* start, uint32_t* count, uint16_t* value);
    void (*rewind)(void* source);
    // Takes a note; false when no more are wanted.
    void* sink;
    bool (*note)(void* sink, const BenchNote* note);
} BenchDecoderJob;

typedef struct {
    const char* name;
    uint8_t input_count;
    const BenchDecoderInput* inputs;
    uint8_t option_count;
    const BenchDecoderOption* options;
    // Returns NULL, or why it can't be done.
    const char* (*decode)(const BenchDecoderJob* job);
    // brief: a few characters for the waveform, else a line for the list
    void (*format)(const BenchNote* note, bool brief, char* text, size_t size);
} BenchDecoder;
