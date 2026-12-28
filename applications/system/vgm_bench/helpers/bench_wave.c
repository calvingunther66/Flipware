#include "bench_wave.h"

#include <stdio.h>
#include <string.h>

int64_t bench_wave_samples(uint32_t pixels, int8_t zoom) {
    return zoom >= 0 ? (int64_t)pixels << zoom : pixels >> -zoom;
}

int8_t bench_wave_fit(uint32_t samples) {
    int8_t zoom = BENCH_ZOOM_MIN;
    while(zoom < BENCH_ZOOM_MAX && bench_wave_samples(BENCH_WAVE_WIDTH, zoom) < samples)
        zoom++;
    return zoom;
}

void bench_wave_render(const BenchCapture* capture, int64_t left, int8_t zoom, BenchWave* wave) {
    memset(wave, 0, sizeof(*wave));
    if(!capture->samples) return;

    BenchReader reader;
    bench_reader_seek(&reader, capture, left > 0 ? left : 0);
    BenchSpan span = {0};
    bool have = bench_reader_next(&reader, &span);
    for(uint32_t x = 0; x < BENCH_WAVE_WIDTH && have; x++) {
        const int64_t first = left + bench_wave_samples(x, zoom);
        int64_t end = left + bench_wave_samples(x + 1, zoom);
        if(end <= first) end = first + 1;
        if(end <= 0) continue;
        // Everything that overlaps the pixel
        while(have && (int64_t)span.start + span.count <= first) {
            have = bench_reader_next(&reader, &span);
        }
        while(have && span.start < end) {
            wave->high[x] |= span.value;
            wave->low[x] |= ~span.value;
            if((int64_t)span.start + span.count > end) break;
            if((int64_t)span.start + span.count == end) {
                have = bench_reader_next(&reader, &span);
                break;
            }
            have = bench_reader_next(&reader, &span);
        }
    }
}

// The parts are small, but looking through all of them takes a while: how far
// to look for an edge that may not be there.
#define SEARCH_PARTS 4

static void seek_part(BenchReader* reader, const BenchCapture* capture, uint8_t part) {
    memset(reader, 0, sizeof(*reader));
    reader->capture = capture;
    reader->part = part;
    if(part < capture->part_count) reader->next = capture->parts[part].start;
}

static uint8_t part_of(const BenchCapture* capture, uint32_t sample) {
    uint8_t part = 0;
    while(part + 1 < capture->part_count && capture->parts[part + 1].start <= sample)
        part++;
    return part;
}

bool bench_wave_measure(
    const BenchCapture* capture,
    uint8_t channel,
    uint32_t sample,
    BenchPeriod* period) {
    const uint16_t bit = 1u << channel;
    const uint8_t here = part_of(capture, sample);
    BenchReader reader;
    seek_part(&reader, capture, here > 1 ? here - 2 : 0);

    BenchSpan span;
    bool before = true; // the first span's start is not an edge
    bool risen = false, fallen = false;
    uint32_t rise = 0, fall = 0;
    while(bench_reader_next(&reader, &span)) {
        const bool level = (span.value & bit) != 0;
        if(level && !before) {
            if(risen && fallen && span.start > sample) {
                *period =
                    (BenchPeriod){.start = rise, .high = fall - rise, .period = span.start - rise};
                return true;
            }
            rise = span.start;
            risen = true;
            fallen = false;
        } else if(!level && before && risen) {
            fall = span.start;
            fallen = true;
        }
        before = level;
        if(reader.part > here + SEARCH_PARTS) break;
    }
    return false;
}

bool bench_wave_edge(
    const BenchCapture* capture,
    uint8_t channel,
    uint32_t sample,
    bool forward,
    uint32_t* edge) {
    const uint16_t bit = 1u << channel;
    const uint8_t here = part_of(capture, sample);
    BenchReader reader;
    seek_part(&reader, capture, here > SEARCH_PARTS ? here - SEARCH_PARTS : 0);

    BenchSpan span;
    if(!bench_reader_next(&reader, &span)) return false;
    bool found = false;
    uint16_t before = span.value;
    while(bench_reader_next(&reader, &span)) {
        const bool change = (span.value ^ before) & bit;
        before = span.value;
        if(forward) {
            if(change && span.start > sample) {
                *edge = span.start;
                return true;
            }
            if(reader.part > here + SEARCH_PARTS) break;
        } else {
            if(span.start >= sample) break;
            if(change) {
                *edge = span.start;
                found = true;
            }
        }
    }
    return found;
}

// value / 1000 of a unit, with up to three digits after the point and no more
// than four that matter
static void format_thousandths(char* text, size_t size, uint64_t value, const char* unit) {
    const unsigned long whole = value / 1000;
    unsigned rest = value % 1000;
    int digits = whole >= 1000 ? 0 : whole >= 100 ? 1 : whole >= 10 ? 2 : 3;
    for(int i = digits; i < 3; i++)
        rest /= 10;
    while(digits && rest % 10 == 0) {
        rest /= 10;
        digits--;
    }
    if(digits) {
        snprintf(text, size, "%lu.%0*u %s", whole, digits, rest, unit);
    } else {
        snprintf(text, size, "%lu %s", whole, unit);
    }
}

void bench_format_time(char* text, size_t size, int64_t samples, uint32_t rate) {
    if(samples < 0 && size > 1) {
        *text++ = '-';
        size--;
        samples = -samples;
    }
    if(!rate) rate = 1;
    const uint64_t whole = samples / rate;
    const uint32_t rest = samples % rate;
    if(whole) {
        format_thousandths(text, size, whole * 1000 + (uint64_t)rest * 1000 / rate, "s");
        return;
    }
    const uint64_t scaled = (uint64_t)rest * 1000000000u;
    const uint64_t ps = scaled / rate * 1000 + scaled % rate * 1000 / rate;
    if(ps < 1000000) {
        format_thousandths(text, size, ps, "ns");
    } else if(ps < 1000000000) {
        format_thousandths(text, size, ps / 1000, "us");
    } else {
        format_thousandths(text, size, ps / 1000000, "ms");
    }
}

void bench_format_rate(char* text, size_t size, uint32_t hertz) {
    if(hertz < 1000) {
        snprintf(text, size, "%lu Hz", (unsigned long)hertz);
    } else if(hertz < 1000000) {
        format_thousandths(text, size, hertz, "kHz");
    } else {
        format_thousandths(text, size, hertz / 1000, "MHz");
    }
}
