#pragma once
/*
 * Loads the decoder plugins and runs them over a capture.
 */
#include "bench_capture.h"
#include "../plugins/bench_decoder.h"

#define BENCH_DECODERS_MAX 12
#define BENCH_NOTES_MAX    2500

typedef struct BenchDecoders BenchDecoders;

BenchDecoders* bench_decoders_alloc(void);
void bench_decoders_free(BenchDecoders* decoders);
uint8_t bench_decoders_count(const BenchDecoders* decoders);
const BenchDecoder* bench_decoders_get(const BenchDecoders* decoders, uint8_t index);

typedef struct {
    const BenchDecoder* decoder; // NULL: nothing decoded
    BenchNote* notes;
    uint16_t count;
    bool cut; // there were more
} BenchDecoded;

void bench_decoded_clear(BenchDecoded* decoded);
// Returns NULL, or why it can't be done.
const char* bench_decode(
    const BenchDecoder* decoder,
    const BenchCapture* capture,
    const uint8_t inputs[BENCH_DECODER_INPUTS_MAX],
    const uint8_t options[BENCH_DECODER_OPTIONS_MAX],
    BenchDecoded* decoded);
