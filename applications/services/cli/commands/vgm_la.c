#include "vgm_la.h"

#include <coproc/coproc.h>
#include <lib/toolbox/args.h>

// The jobs of CoprocTaskBench: see app/bench/bench_job.h in the VGM firmware.
#define LA_START  0x01
#define LA_STATUS 0x02
#define LA_READ   0x04
#define LA_FREE   0x05

#define LA_STATE_DONE   3
#define LA_STATE_FAILED 4

#define LA_CHANNELS    11
#define LA_ANSWER_SIZE 4096 // what the module sends at most
#define LA_TIMEOUT_MS  1500

static const uint8_t la_pins[LA_CHANNELS] = {16, 17, 22, 23, 26, 27, 28, 29, 21, 24, 25};

typedef struct {
    uint32_t edges;
    uint32_t first_rise; // sample
    uint32_t last_rise;
    uint32_t rises;
    uint32_t high; // samples
} LaChannel;

typedef struct {
    Coproc* coproc;
    uint8_t answer[LA_ANSWER_SIZE];
    size_t size;
    LaChannel channels[LA_CHANNELS];
    uint32_t samples;
    uint16_t value;
} La;

static uint32_t la_get(const uint8_t* data, uint8_t size) {
    uint32_t value = 0;
    memcpy(&value, data, size);
    return value;
}

static bool la_job(La* la, const uint8_t* job, size_t size, size_t expected) {
    la->size = sizeof(la->answer);
    if(!coproc_run(
           la->coproc, CoprocTaskBench, job, size, la->answer, &la->size, LA_TIMEOUT_MS, NULL) ||
       !la->size) {
        printf("VGM: no answer\r\n");
        return false;
    }
    if(la->answer[0] || la->size < expected) {
        printf(
            "VGM: refused (%u)%s\r\n",
            la->answer[0],
            la->answer[0] == 2 ? ": a computer is using the analyzer" : "");
        return false;
    }
    return true;
}

static void la_run(La* la, uint16_t value, uint32_t count) {
    const uint16_t changed = la->samples ? la->value ^ value : 0;
    for(uint8_t i = 0; i < LA_CHANNELS; i++) {
        LaChannel* channel = &la->channels[i];
        const uint16_t bit = 1u << i;
        if(value & bit) channel->high += count;
        if(!(changed & bit)) continue;
        channel->edges++;
        if(!(value & bit)) continue;
        if(!channel->rises++) channel->first_rise = la->samples;
        channel->last_rise = la->samples;
    }
    la->value = value;
    la->samples += count;
}

// Runs are a u16 with the value in bits 0-10 and the count in the rest; a
// count of 0 means that it follows as a varint.
static bool la_runs(La* la, const uint8_t* at, const uint8_t* end) {
    while(end - at >= 2) {
        const uint16_t head = la_get(at, 2);
        uint32_t count = head >> 11;
        at += 2;
        if(!count) {
            uint8_t shift = 0;
            do {
                if(at == end || shift > 28) return false;
                count |= (uint32_t)(*at & 0x7F) << shift;
                shift += 7;
            } while(*at++ & 0x80);
        }
        la_run(la, head & 0x7FF, count);
    }
    return at == end;
}

static void la_report(const La* la, uint32_t rate) {
    printf("%lu samples at %lu Hz\r\n", (unsigned long)la->samples, (unsigned long)rate);
    if(!la->samples) return;
    for(uint8_t i = 0; i < LA_CHANNELS; i++) {
        const LaChannel* channel = &la->channels[i];
        printf(
            "GPIO %u: %lu edges, high %lu%%",
            la_pins[i],
            (unsigned long)channel->edges,
            (unsigned long)((uint64_t)channel->high * 100 / la->samples));
        if(channel->rises > 1) {
            const uint32_t span = channel->last_rise - channel->first_rise;
            printf(
                ", %lu Hz",
                (unsigned long)(((uint64_t)rate * (channel->rises - 1) + span / 2) / span));
        }
        printf("\r\n");
    }
}

static void la_capture(La* la, PipeSide* pipe, uint32_t rate, uint32_t samples) {
    uint8_t job[25] = {LA_START, 0xFF, 0x07}; // all channels, no trigger
    memcpy(&job[3], &rate, 4);
    memcpy(&job[7], &samples, 4);
    if(!la_job(la, job, sizeof(job), 5)) return;

    const uint8_t status = LA_STATUS;
    do {
        if(!la_job(la, &status, 1, 24)) return;
        if(la->answer[1] == LA_STATE_FAILED) {
            printf("VGM: the signals change too fast for this rate\r\n");
            return;
        }
        if(la->answer[1] == LA_STATE_DONE) break;
        furi_delay_ms(20);
    } while(!cli_is_pipe_broken_or_is_etx_next_char(pipe));
    if(la->answer[1] != LA_STATE_DONE) return;
    if(la->answer[3]) printf("(the module's memory is full)\r\n");
    rate = la_get(&la->answer[4], 4);

    for(uint16_t part = 0;; part++) {
        const uint8_t read[3] = {LA_READ, part, part >> 8};
        if(!la_job(la, read, sizeof(read), 4)) return;
        if(!la_runs(la, &la->answer[4], &la->answer[la->size])) {
            printf("VGM: bad data\r\n");
            return;
        }
        if(!la->answer[3]) break;
    }
    la_report(la, rate);
}

void coproc_cli_la(PipeSide* pipe, FuriString* args) {
    int rate = 1000000, samples = 100000;
    if(furi_string_size(args) &&
       (!args_read_int_and_trim(args, &rate) || rate < 1000 ||
        (furi_string_size(args) && (!args_read_int_and_trim(args, &samples) || samples < 1)))) {
        printf("Usage: vgm la [samples per second] [samples]\r\n");
        return;
    }
    La* la = malloc(sizeof(La));
    la->coproc = furi_record_open(RECORD_COPROC);
    if(!coproc_is_available(la->coproc)) {
        printf("VGM: not attached\r\n");
    } else if(!coproc_supports(la->coproc, CoprocTaskBench)) {
        printf("VGM: no logic analyzer (install or update the Flipware VGM fw)\r\n");
    } else {
        la_capture(la, pipe, rate, samples);
        const uint8_t release = LA_FREE;
        size_t size = sizeof(la->answer);
        coproc_run(
            la->coproc, CoprocTaskBench, &release, 1, la->answer, &size, LA_TIMEOUT_MS, NULL);
    }
    furi_record_close(RECORD_COPROC);
    free(la);
}
