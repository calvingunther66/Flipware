// UART: one line. Finds the speed itself unless it is told.
#include "bench_signal.h"

#include <flipper_application/flipper_application.h>
#include <stdio.h>

#define FLAG_PARITY  0x01
#define FLAG_FRAMING 0x02

enum {
    OptionBaud,
    OptionBits,
    OptionParity,
    OptionInverted,
};

static const uint32_t bauds[] = {
    0,
    1200,
    2400,
    4800,
    9600,
    19200,
    31250,
    38400,
    57600,
    115200,
    230400,
    460800,
    921600,
    1000000,
    2000000,
};
static const char* const baud_names[] = {
    "Auto",
    "1200",
    "2400",
    "4800",
    "9600",
    "19200",
    "31250",
    "38400",
    "57600",
    "115200",
    "230400",
    "460800",
    "921600",
    "1M",
    "2M",
};

// The shortest pulses are one bit long. Averages those of about that length,
// and takes the standard speed that is within 4 % of it, if there is one.
static uint32_t find_baud(const BenchDecoderJob* job, uint16_t line) {
    BenchSignal signal;
    uint32_t shortest = UINT32_MAX;
    uint64_t sum = 0;
    uint32_t count = 0;
    for(uint8_t pass = 0; pass < 2; pass++) {
        if(!bench_signal_begin(&signal, job)) return 0;
        uint32_t edge = 0;
        bool first = true; // the first level started before the capture
        while(bench_signal_next(&signal)) {
            if(!((signal.value ^ signal.before) & line)) continue;
            const uint32_t length = signal.start - edge;
            edge = signal.start;
            if(first) {
                first = false;
                continue;
            }
            if(pass == 0) {
                // One sample is more likely a glitch than a bit.
                if(length > 1 && length < shortest) shortest = length;
            } else if(length > 1 && length <= shortest + shortest / 4 + 1) {
                sum += length;
                count++;
            }
        }
    }
    if(!count) return 0;
    const uint32_t baud = (uint64_t)job->rate * count / sum;
    for(uint8_t i = 1; i < sizeof(bauds) / sizeof(bauds[0]); i++) {
        const uint32_t apart = baud > bauds[i] ? baud - bauds[i] : bauds[i] - baud;
        if(apart <= bauds[i] / 25) return bauds[i];
    }
    return baud;
}

typedef struct {
    uint16_t line;
    uint16_t idle; // the level of the line between bytes
    uint32_t baud;
    uint8_t data_bits;
    uint8_t parity;
} UartSetup;

// Reads bytes from a sample on: 0, or where a start bit begins. When a capture
// starts in the middle of a byte the first ones can come out wrong. With find
// it takes no notes, but returns the start of the first byte after a pause if
// there was something wrong before, and else 0.
static uint32_t
    uart_read(const BenchDecoderJob* job, const UartSetup* setup, uint32_t from, bool find) {
    const uint16_t line = setup->line, idle = setup->idle;
    const uint8_t stop_bit = 1 + setup->data_bits + (setup->parity ? 1 : 0);

    // The middle of bit n, counted from the start bit
#define MIDDLE(n) (start + (uint32_t)(((uint64_t)(2 * (n) + 1) * job->rate) / (2u * setup->baud)))
    BenchSignal signal;
    if(!bench_signal_begin(&signal, job)) return 0;
    if(from && !bench_signal_to(&signal, from)) return 0;
    uint32_t idle_since = 0;
    bool wrong = false;
    while(true) {
        while(!((signal.before & line) == idle && (signal.value & line) != idle)) {
            if(!bench_signal_next(&signal)) return 0;
        }
        const uint32_t start = signal.start;
        if(find && start - idle_since >= MIDDLE(stop_bit) - start) return wrong ? start : 0;
        if(!bench_signal_to(&signal, MIDDLE(0))) return 0;
        if((signal.value & line) == idle) continue; // a glitch

        BenchNote note = {.start = start};
        uint8_t ones = 0;
        for(uint8_t bit = 0; bit < setup->data_bits; bit++) {
            if(!bench_signal_to(&signal, MIDDLE(1 + bit))) return 0;
            if((signal.value & line) == idle) {
                note.value |= 1u << bit;
                ones++;
            }
        }
        if(setup->parity) {
            if(!bench_signal_to(&signal, MIDDLE(stop_bit - 1))) return 0;
            if((signal.value & line) == idle) ones++;
            if((ones & 1) != (setup->parity == 2)) note.flags |= FLAG_PARITY | BENCH_NOTE_ERROR;
        }
        if(!bench_signal_to(&signal, MIDDLE(stop_bit))) return 0;
        const bool stopped = (signal.value & line) == idle;
        if(!stopped) note.flags |= FLAG_FRAMING | BENCH_NOTE_ERROR;
        note.end = MIDDLE(stop_bit);
        if(note.flags) wrong = true;
        if(!find && !job->note(job->sink, &note)) return 0;
        // The next start bit begins at an edge after this.
        idle_since = note.end;
        if(stopped) {
            signal.before = signal.value;
        } else {
            while((signal.value & line) != idle) {
                if(!bench_signal_next(&signal)) return 0;
            }
            idle_since = signal.start;
        }
    }
#undef MIDDLE
}

static const char* uart_decode(const BenchDecoderJob* job) {
    UartSetup setup = {
        .line = bench_channel_bit(job->inputs[0]),
        .baud = bauds[job->options[OptionBaud]],
        .data_bits = 8 - job->options[OptionBits],
        .parity = job->options[OptionParity],
    };
    setup.idle = job->options[OptionInverted] ? 0 : setup.line;
    if(!setup.baud) {
        setup.baud = find_baud(job, setup.line);
        if(!setup.baud) return "No signal on this pin";
    }
    if(job->rate < setup.baud * 3u) return "Sampled too slowly";
    uart_read(job, &setup, uart_read(job, &setup, 0, true), false);
    return NULL;
}

static void uart_format(const BenchNote* note, bool brief, char* text, size_t size) {
    const bool letter = note->value > 0x20 && note->value < 0x7F;
    if(brief) {
        if(letter) {
            snprintf(text, size, "%c", note->value);
        } else {
            snprintf(text, size, "%02X", note->value);
        }
        return;
    }
    const char* problem = note->flags & FLAG_FRAMING ? " no stop bit" :
                          note->flags & FLAG_PARITY  ? " parity" :
                                                       "";
    if(letter) {
        snprintf(text, size, "%02X '%c'%s", note->value, note->value, problem);
    } else {
        snprintf(text, size, "%02X%s", note->value, problem);
    }
}

static const BenchDecoderInput uart_inputs[] = {{.name = "Line"}};
static const char* const bits_names[] = {"8", "7", "6", "5"};
static const char* const parity_names[] = {"None", "Even", "Odd"};
static const char* const yes_no[] = {"No", "Yes"};
static const BenchDecoderOption uart_options[] = {
    [OptionBaud] = {.name = "Baud", .values = baud_names, .count = 15},
    [OptionBits] = {.name = "Bits", .values = bits_names, .count = 4},
    [OptionParity] = {.name = "Parity", .values = parity_names, .count = 3},
    [OptionInverted] = {.name = "Inverted", .values = yes_no, .count = 2},
};

static const BenchDecoder uart = {
    .name = "UART",
    .input_count = 1,
    .inputs = uart_inputs,
    .option_count = 4,
    .options = uart_options,
    .decode = uart_decode,
    .format = uart_format,
};

static const FlipperAppPluginDescriptor uart_descriptor = {
    .appid = BENCH_DECODER_APP_ID,
    .ep_api_version = BENCH_DECODER_API_VERSION,
    .entry_point = &uart,
};

const FlipperAppPluginDescriptor* bench_uart_ep(void) {
    return &uart_descriptor;
}
