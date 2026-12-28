// I2C: starts, addresses, bytes and whether they were acknowledged.
#include "bench_signal.h"

#include <flipper_application/flipper_application.h>
#include <stdio.h>

typedef enum {
    I2cStart, // value: 1 for a repeated start
    I2cAddress, // value: the byte, with the read bit
    I2cData,
    I2cStop,
} I2cType;

#define FLAG_NACK 0x01

static const char* i2c_decode(const BenchDecoderJob* job) {
    const uint16_t scl = bench_channel_bit(job->inputs[0]);
    const uint16_t sda = bench_channel_bit(job->inputs[1]);
    if(scl == sda) return "SCL and SDA are the same";

    BenchSignal signal;
    if(!bench_signal_begin(&signal, job)) return NULL;
    BenchNote note = {0};
    bool running = false; // between a start and a stop
    bool address = false; // comes next
    uint8_t bits = 0;
    while(bench_signal_next(&signal)) {
        const uint16_t changed = signal.before ^ signal.value;
        if((changed & sda) && !(changed & scl) && (signal.value & scl)) {
            // SDA moves while SCL is high: the start, or the stop
            const bool start = !(signal.value & sda);
            if(!start && !running) continue; // the capture began in between
            const BenchNote edge = {
                .start = signal.start,
                .end = bench_signal_end(&signal),
                .type = start ? I2cStart : I2cStop,
                .value = start && running,
            };
            if(!job->note(job->sink, &edge)) return NULL;
            running = start;
            address = start;
            bits = 0;
        } else if((changed & scl) && (signal.value & scl) && running) {
            if(bits == 0) {
                note = (BenchNote){.start = signal.start, .type = address ? I2cAddress : I2cData};
            }
            const bool bit = signal.value & sda;
            if(bits < 8) {
                note.value = note.value << 1 | bit;
                bits++;
            } else {
                if(bit) note.flags = FLAG_NACK;
                note.end = bench_signal_end(&signal);
                bits = 0;
                address = false;
                if(!job->note(job->sink, &note)) return NULL;
            }
        }
    }
    return NULL;
}

static void i2c_format(const BenchNote* note, bool brief, char* text, size_t size) {
    const char* nack = note->flags & FLAG_NACK ? (brief ? "!" : " NACK") : "";
    switch(note->type) {
    case I2cStart:
        snprintf(text, size, brief ? "S" : note->value ? "Repeated start" : "Start");
        break;
    case I2cStop:
        snprintf(text, size, brief ? "P" : "Stop");
        break;
    case I2cAddress:
        if(brief) {
            snprintf(text, size, "%02X%c%s", note->value >> 1, note->value & 1 ? 'r' : 'w', nack);
        } else {
            snprintf(
                text,
                size,
                "%s 0x%02X%s",
                note->value & 1 ? "Read" : "Write",
                note->value >> 1,
                nack);
        }
        break;
    default:
        snprintf(text, size, "%02X%s", note->value, nack);
        break;
    }
}

static const BenchDecoderInput i2c_inputs[] = {{.name = "SCL"}, {.name = "SDA"}};

static const BenchDecoder i2c = {
    .name = "I2C",
    .input_count = 2,
    .inputs = i2c_inputs,
    .decode = i2c_decode,
    .format = i2c_format,
};

static const FlipperAppPluginDescriptor i2c_descriptor = {
    .appid = BENCH_DECODER_APP_ID,
    .ep_api_version = BENCH_DECODER_API_VERSION,
    .entry_point = &i2c,
};

const FlipperAppPluginDescriptor* bench_i2c_ep(void) {
    return &i2c_descriptor;
}
