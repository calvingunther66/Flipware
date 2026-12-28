// 1-Wire: resets, and bytes with the low bit first. Standard speed.
#include "bench_signal.h"

#include <flipper_application/flipper_application.h>
#include <stdio.h>

typedef enum {
    OneWireReset, // value: 1 if a device answered
    OneWireByte,
} OneWireType;

#define FLAG_COMMAND 0x01 // the first byte after a reset

static uint32_t to_samples(uint32_t rate, uint32_t us) {
    return (uint64_t)rate * us / 1000000u;
}

static const char* one_wire_decode(const BenchDecoderJob* job) {
    if(job->rate < 200000) return "Needs 200 kHz or more";
    const uint16_t line = bench_channel_bit(job->inputs[0]);
    const uint32_t reset_min = to_samples(job->rate, 400);
    const uint32_t one_max = to_samples(job->rate, 20);
    // Devices answer within 60 us and pull for 60 to 240 us
    const uint32_t presence_from = to_samples(job->rate, 10);
    const uint32_t presence_until = to_samples(job->rate, 80);
    // The bits of a byte follow each other closely
    const uint32_t gap_max = to_samples(job->rate, 1000);

    BenchSignal signal;
    if(!bench_signal_begin(&signal, job)) return NULL;
    BenchNote note = {0};
    uint8_t bits = 0;
    bool command = false;
    uint32_t reset_end = 0, last_low = 0;
    bool reset_open = false; // may still be answered

    while(true) {
        // The next time the line goes low, and for how long
        while(!((signal.before & line) && !(signal.value & line))) {
            if(!bench_signal_next(&signal)) {
                if(reset_open) job->note(job->sink, &note);
                return NULL;
            }
        }
        const uint32_t fall = signal.start;
        while(!(signal.value & line)) {
            if(!bench_signal_next(&signal)) {
                if(reset_open) job->note(job->sink, &note);
                return NULL;
            }
        }
        const uint32_t rise = signal.start;
        const uint32_t low = rise - fall;

        if(reset_open) {
            const uint32_t wait = fall - reset_end;
            if(wait >= presence_from && wait <= presence_until && low > one_max) {
                note.value = 1;
                note.end = rise;
            }
            reset_open = false;
            if(!job->note(job->sink, &note)) return NULL;
            if(note.value) continue;
        }
        if(low >= reset_min) {
            note = (BenchNote){.start = fall, .end = rise, .type = OneWireReset};
            reset_open = true;
            reset_end = rise;
            bits = 0;
            command = true;
            continue;
        }
        if(bits && fall - last_low > gap_max) bits = 0;
        last_low = fall;
        if(bits == 0) {
            note = (BenchNote){.start = fall, .type = OneWireByte};
            if(command) note.flags = FLAG_COMMAND;
        }
        if(low <= one_max) note.value |= 1u << bits;
        note.end = rise;
        if(++bits == 8) {
            bits = 0;
            command = false;
            if(!job->note(job->sink, &note)) return NULL;
        }
    }
}

static const char* command_name(uint8_t command) {
    switch(command) {
    case 0x33:
        return "Read ROM";
    case 0x55:
        return "Match ROM";
    case 0xCC:
        return "Skip ROM";
    case 0xEC:
        return "Alarm search";
    case 0xF0:
        return "Search ROM";
    default:
        return NULL;
    }
}

static void one_wire_format(const BenchNote* note, bool brief, char* text, size_t size) {
    if(note->type == OneWireReset) {
        if(brief) {
            snprintf(text, size, note->value ? "RST" : "RST?");
        } else {
            snprintf(text, size, note->value ? "Reset, answered" : "Reset, no answer");
        }
        return;
    }
    const char* name = note->flags & FLAG_COMMAND ? command_name(note->value) : NULL;
    if(name && !brief) {
        snprintf(text, size, "%02X %s", note->value, name);
    } else {
        snprintf(text, size, "%02X", note->value);
    }
}

static const BenchDecoderInput one_wire_inputs[] = {{.name = "Data"}};

static const BenchDecoder one_wire = {
    .name = "1-Wire",
    .input_count = 1,
    .inputs = one_wire_inputs,
    .decode = one_wire_decode,
    .format = one_wire_format,
};

static const FlipperAppPluginDescriptor one_wire_descriptor = {
    .appid = BENCH_DECODER_APP_ID,
    .ep_api_version = BENCH_DECODER_API_VERSION,
    .entry_point = &one_wire,
};

const FlipperAppPluginDescriptor* bench_one_wire_ep(void) {
    return &one_wire_descriptor;
}
