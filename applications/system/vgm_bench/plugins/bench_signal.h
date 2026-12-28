#pragma once
/*
 * For decoders: looks at the capture as levels at a time, going forward.
 */
#include "bench_decoder.h"

typedef struct {
    const BenchDecoderJob* job;
    uint32_t start;
    uint32_t count;
    uint16_t value; // now
    uint16_t before; // in the stretch before this one
    bool ended;
} BenchSignal;

// On to the next stretch. False at the end of the capture.
static inline bool bench_signal_next(BenchSignal* signal) {
    uint32_t start, count;
    uint16_t value;
    if(signal->ended || !signal->job->next(signal->job->source, &start, &count, &value)) {
        signal->ended = true;
        return false;
    }
    signal->before = signal->value;
    signal->value = value;
    signal->start = start;
    signal->count = count;
    return true;
}

static inline bool bench_signal_begin(BenchSignal* signal, const BenchDecoderJob* job) {
    *signal = (BenchSignal){.job = job};
    job->rewind(job->source);
    if(!bench_signal_next(signal)) return false;
    signal->before = signal->value;
    return true;
}

// Goes to the stretch that has the sample.
static inline bool bench_signal_to(BenchSignal* signal, uint32_t sample) {
    while(!signal->ended && signal->start + (signal->count - 1) < sample) {
        if(!bench_signal_next(signal)) return false;
    }
    return !signal->ended;
}

static inline uint32_t bench_signal_end(const BenchSignal* signal) {
    return signal->start + signal->count;
}

static inline uint16_t bench_channel_bit(uint8_t channel) {
    return channel == BENCH_DECODER_NO_CHANNEL ? 0 : 1u << channel;
}
