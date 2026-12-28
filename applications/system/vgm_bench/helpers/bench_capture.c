#include "bench_capture.h"

#include <stdlib.h>
#include <string.h>

// A run is a little-endian u16 with the value in bits 0-10 and the count in
// bits 11-15. A count of 0 means that it follows as a varint. Returns the bytes
// it takes, 0 if it isn't valid.
static size_t run_decode(const uint8_t* data, size_t size, uint16_t* value, uint32_t* count) {
    if(size < 2) return 0;
    const uint16_t head = data[0] | (data[1] << 8);
    *value = head & 0x7FF;
    *count = head >> 11;
    if(*count) return 2;
    for(size_t at = 2; at < size && at < 7; at++) {
        const uint8_t shift = 7 * (at - 2);
        const uint8_t bits = data[at] & 0x7F;
        if(shift == 28 && bits > 0xF) return 0;
        *count |= (uint32_t)bits << shift;
        if(!(data[at] & 0x80)) return *count ? at + 1 : 0;
    }
    return 0;
}

void bench_capture_clear(BenchCapture* capture) {
    for(uint8_t i = 0; i < capture->part_count; i++)
        free(capture->parts[i].data);
    memset(capture, 0, sizeof(*capture));
}

bool bench_capture_append(BenchCapture* capture, const uint8_t* data, size_t size) {
    if(!size) return true;
    if(capture->part_count == BENCH_CAPTURE_PARTS_MAX || size > UINT16_MAX) return false;
    uint32_t samples = capture->samples;
    for(size_t at = 0; at < size;) {
        uint16_t value;
        uint32_t count;
        const size_t used = run_decode(data + at, size - at, &value, &count);
        if(!used || samples + count < samples) return false;
        samples += count;
        at += used;
    }
    BenchCapturePart* part = &capture->parts[capture->part_count];
    part->data = malloc(size);
    if(!part->data) return false;
    memcpy(part->data, data, size);
    part->size = size;
    part->start = capture->samples;
    capture->part_count++;
    capture->bytes += size;
    capture->samples = samples;
    return true;
}

void bench_reader_seek(BenchReader* reader, const BenchCapture* capture, uint32_t sample) {
    memset(reader, 0, sizeof(*reader));
    reader->capture = capture;
    while(reader->part + 1 < capture->part_count &&
          capture->parts[reader->part + 1].start <= sample) {
        reader->part++;
    }
    if(!capture->part_count) return;
    reader->next = capture->parts[reader->part].start;
    BenchReader ahead = *reader;
    BenchSpan span;
    while(bench_reader_next(&ahead, &span) && span.start + (span.count - 1) < sample) {
        *reader = ahead;
    }
}

bool bench_reader_next(BenchReader* reader, BenchSpan* span) {
    const BenchCapture* capture = reader->capture;
    if(reader->part >= capture->part_count) return false;
    if(reader->at >= capture->parts[reader->part].size) {
        if(++reader->part >= capture->part_count) return false;
        reader->at = 0;
    }
    const BenchCapturePart* part = &capture->parts[reader->part];
    const size_t used =
        run_decode(part->data + reader->at, part->size - reader->at, &span->value, &span->count);
    if(!used) return false;
    span->start = reader->next;
    reader->at += used;
    reader->next += span->count;
    return true;
}
