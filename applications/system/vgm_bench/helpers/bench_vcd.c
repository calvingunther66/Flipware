#include "bench_vcd.h"

#include <stdio.h>
#include <string.h>

#define CHANNELS 11

typedef struct {
    BenchVcdWrite write;
    void* context;
    char text[256];
    size_t used;
    bool ok;
} Out;

static void out_flush(Out* out) {
    if(out->ok && out->used) out->ok = out->write(out->context, out->text, out->used);
    out->used = 0;
}

static void out_text(Out* out, const char* text) {
    const size_t size = strlen(text);
    if(out->used + size > sizeof(out->text)) out_flush(out);
    memcpy(out->text + out->used, text, size);
    out->used += size;
}

bool bench_vcd_write(
    const BenchCapture* capture,
    const char* const* names,
    BenchVcdWrite write,
    void* context) {
    Out out = {.write = write, .context = context, .ok = true};
    char line[48];

    // Programs accept 1, 10 or 100 of a unit. Take the longest that a sample
    // is a whole number of, because PulseView makes one sample of its own for
    // each. Rates that never fit are rounded to 1 ns, or to 100 ps if high.
    uint64_t pace = 10; // of them in a second
    const char* unit = "100ms";
    static const char* const units[] = {
        "100ms", "10ms", "1ms", "100us", "10us", "1us", "100ns", "10ns", "1ns", "100ps"};
    for(uint8_t i = 0;; i++, pace *= 10) {
        unit = units[i];
        if(pace % capture->rate == 0 || i == 9) break;
        if(i == 8 && capture->rate <= 50000000) break;
    }

    snprintf(line, sizeof(line), "$timescale %s $end\n", unit);
    out_text(&out, line);
    out_text(&out, "$scope module vgm $end\n");
    for(uint8_t i = 0; i < CHANNELS; i++) {
        if(!(capture->channels & (1u << i))) continue;
        snprintf(line, sizeof(line), "$var wire 1 %c GPIO%s $end\n", 'A' + i, names[i]);
        out_text(&out, line);
    }
    out_text(&out, "$upscope $end\n$enddefinitions $end\n");

    BenchReader reader;
    BenchSpan span;
    uint16_t before = 0;
    uint32_t end = 0;
    bench_reader_seek(&reader, capture, 0);
#define TIME(sample)                                       \
    (unsigned long long)((sample) / capture->rate * pace + \
                         ((sample) % capture->rate * pace + capture->rate / 2) / capture->rate)
    while(out.ok && bench_reader_next(&reader, &span)) {
        const uint16_t changed = (span.start ? span.value ^ before : 0xFFFF) & capture->channels;
        before = span.value;
        end = span.start + span.count;
        if(!changed) continue;
        snprintf(line, sizeof(line), "#%llu", TIME((uint64_t)span.start));
        out_text(&out, line);
        for(uint8_t i = 0; i < CHANNELS; i++) {
            if(!(changed & (1u << i))) continue;
            snprintf(line, sizeof(line), " %c%c", span.value & (1u << i) ? '1' : '0', 'A' + i);
            out_text(&out, line);
        }
        out_text(&out, "\n");
    }
    snprintf(line, sizeof(line), "#%llu\n", TIME((uint64_t)end));
    out_text(&out, line);
#undef TIME
    out_flush(&out);
    return out.ok;
}
