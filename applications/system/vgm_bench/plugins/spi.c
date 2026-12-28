// SPI: the bytes of one or both data lines.
#include "bench_signal.h"

#include <flipper_application/flipper_application.h>
#include <stdio.h>

enum {
    InputClock,
    InputOut,
    InputIn,
    InputSelect,
};
enum {
    OptionMode,
    OptionOrder,
    OptionSelect,
};

// The value has the byte of MOSI below, and the byte of MISO above.
#define FLAG_OUT 0x01
#define FLAG_IN  0x02

static const char* spi_decode(const BenchDecoderJob* job) {
    const uint16_t clock = bench_channel_bit(job->inputs[InputClock]);
    const uint16_t out = bench_channel_bit(job->inputs[InputOut]);
    const uint16_t in = bench_channel_bit(job->inputs[InputIn]);
    const uint16_t select = bench_channel_bit(job->inputs[InputSelect]);
    if(!(out | in)) return "Choose a data line";
    if((clock & (out | in | select)) || (out & in) || (select & (out | in))) {
        return "Two inputs are the same";
    }
    const uint8_t mode = job->options[OptionMode];
    const bool rising = mode == 0 || mode == 3; // the edge to sample at
    const bool low_first = job->options[OptionOrder];
    const uint16_t selected = job->options[OptionSelect] ? select : 0;

    BenchSignal signal;
    if(!bench_signal_begin(&signal, job)) return NULL;
    BenchNote note = {0};
    uint8_t bits = 0;
    while(bench_signal_next(&signal)) {
        if(select && (signal.value & select) != selected) {
            bits = 0;
            continue;
        }
        const uint16_t changed = signal.before ^ signal.value;
        if(select && (changed & select)) bits = 0; // just selected
        if(!(changed & clock) || ((signal.value & clock) != 0) != rising) continue;
        if(bits == 0) {
            note = (BenchNote){
                .start = signal.start,
                .flags = (out ? FLAG_OUT : 0) | (in ? FLAG_IN : 0),
            };
        }
        const uint16_t bit = low_first ? 1u << bits : 0x80u >> bits;
        if(signal.value & out) note.value |= bit;
        if(signal.value & in) note.value |= bit << 8;
        note.end = bench_signal_end(&signal);
        if(++bits == 8) {
            bits = 0;
            if(!job->note(job->sink, &note)) return NULL;
        }
    }
    return NULL;
}

static void spi_format(const BenchNote* note, bool brief, char* text, size_t size) {
    const uint8_t out = note->value, in = note->value >> 8;
    if(note->flags == (FLAG_OUT | FLAG_IN)) {
        snprintf(text, size, brief ? "%02X/%02X" : "out %02X  in %02X", out, in);
    } else {
        snprintf(text, size, "%02X", note->flags == FLAG_OUT ? out : in);
    }
}

static const BenchDecoderInput spi_inputs[] = {
    [InputClock] = {.name = "SCK"},
    [InputOut] = {.name = "MOSI", .optional = true},
    [InputIn] = {.name = "MISO", .optional = true},
    [InputSelect] = {.name = "CS", .optional = true},
};
static const char* const mode_names[] = {"0", "1", "2", "3"};
static const char* const order_names[] = {"MSB", "LSB"};
static const char* const select_names[] = {"Low", "High"};
static const BenchDecoderOption spi_options[] = {
    [OptionMode] = {.name = "Mode", .values = mode_names, .count = 4},
    [OptionOrder] = {.name = "First bit", .values = order_names, .count = 2},
    [OptionSelect] = {.name = "CS active", .values = select_names, .count = 2},
};

static const BenchDecoder spi = {
    .name = "SPI",
    .input_count = 4,
    .inputs = spi_inputs,
    .option_count = 3,
    .options = spi_options,
    .decode = spi_decode,
    .format = spi_format,
};

static const FlipperAppPluginDescriptor spi_descriptor = {
    .appid = BENCH_DECODER_APP_ID,
    .ep_api_version = BENCH_DECODER_API_VERSION,
    .entry_point = &spi,
};

const FlipperAppPluginDescriptor* bench_spi_ep(void) {
    return &spi_descriptor;
}
