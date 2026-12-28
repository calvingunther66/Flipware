#include "bench_synth.h"
#include "helpers/bench_vcd.h"
#include "helpers/bench_wave.h"
#include "plugins/bench_decoder.h"

#include <flipper_application/flipper_application.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const FlipperAppPluginDescriptor* bench_uart_ep(void);
const FlipperAppPluginDescriptor* bench_i2c_ep(void);
const FlipperAppPluginDescriptor* bench_spi_ep(void);
const FlipperAppPluginDescriptor* bench_one_wire_ep(void);

static int checks, failures;
#define CHECK(condition, ...)                                           \
    do {                                                                \
        checks++;                                                       \
        if(!(condition)) {                                              \
            failures++;                                                 \
            printf("FAIL %s:%d: %s  ", __func__, __LINE__, #condition); \
            printf(" " __VA_ARGS__);                                    \
            printf("\n");                                               \
        }                                                               \
    } while(0)

static uint32_t seed = 7;
static uint32_t rnd(uint32_t limit) {
    seed = seed * 1103515245u + 12345u;
    return ((seed >> 8) & 0x7FFFFF) % limit;
}

// ---- making captures ------------------------------------------------------

typedef struct {
    BenchCapture capture;
    uint8_t part[4096];
    size_t size;
    size_t part_max;
    uint32_t stretch; // makes every step this many samples longer
    uint16_t value; // joins equal neighbours, like the module does
    uint32_t count;
} Maker;

static void maker_flush(Maker* maker) {
    CHECK(bench_capture_append(&maker->capture, maker->part, maker->size));
    maker->size = 0;
}

static void maker_put(Maker* maker) {
    if(!maker->count) return;
    if(maker->size + 7 > maker->part_max) maker_flush(maker);
    uint8_t* out = maker->part + maker->size;
    const uint32_t count = maker->count;
    const uint16_t head = maker->value | (count < 32 ? count << 11 : 0);
    *out++ = head;
    *out++ = head >> 8;
    if(count >= 32) {
        uint32_t left = count;
        do {
            *out++ = (left & 0x7F) | (left > 0x7F ? 0x80 : 0);
            left >>= 7;
        } while(left);
    }
    maker->size = out - maker->part;
    maker->count = 0;
}

static bool maker_sink(void* context, uint16_t value, uint32_t count) {
    Maker* maker = context;
    count *= maker->stretch;
    if(value != maker->value) {
        maker_put(maker);
        maker->value = value;
    }
    maker->count += count;
    return true;
}

static void maker_begin(Maker* maker, uint32_t rate, uint32_t stretch) {
    memset(maker, 0, sizeof(*maker));
    maker->part_max = 300 + rnd(3700);
    maker->stretch = stretch;
    maker->capture.rate = rate;
}

static void maker_end(Maker* maker) {
    maker_put(maker);
    maker_flush(maker);
}

// ---- captures ------------------------------------------------------------

static void test_capture(void) {
    static uint16_t samples[200000];
    uint32_t count = 0;
    static Maker maker;
    maker_begin(&maker, 1000000, 1);
    maker.part_max = 100; // many of them
    while(count < sizeof(samples) / 2 - 3000) {
        const uint16_t value = rnd(0x800);
        const uint32_t run = 1 + rnd(rnd(3) ? 20 : 3000);
        maker_sink(&maker, value, run);
        for(uint32_t i = 0; i < run; i++)
            samples[count++] = value;
    }
    maker_end(&maker);
    const BenchCapture* capture = &maker.capture;
    CHECK(capture->samples == count && capture->part_count > 1);

    for(int i = 0; i < 2000; i++) {
        const uint32_t at = rnd(count);
        BenchReader reader;
        BenchSpan span;
        bench_reader_seek(&reader, capture, at);
        CHECK(bench_reader_next(&reader, &span));
        CHECK(span.start <= at && at - span.start < span.count, "%u", at);
        CHECK(span.value == samples[at]);
    }
    BenchReader reader;
    BenchSpan span;
    uint32_t next = 0;
    bench_reader_seek(&reader, capture, 0);
    while(bench_reader_next(&reader, &span)) {
        CHECK(span.start == next && samples[span.start] == span.value);
        next += span.count;
    }
    CHECK(next == count);

    // Every pixel against the samples it covers
    BenchWave wave;
    for(int i = 0; i < 400; i++) {
        const int8_t zoom = -4 + (int)rnd(16);
        const int64_t left = (int64_t)rnd(count + 4000) - 2000;
        bench_wave_render(capture, left, zoom, &wave);
        for(int x = 0; x < BENCH_WAVE_WIDTH; x++) {
            int64_t first = left + (zoom >= 0 ? (int64_t)x << zoom : x >> -zoom);
            int64_t end = zoom >= 0 ? first + (1 << zoom) : first + 1;
            uint16_t high = 0, low = 0;
            for(; first < end; first++) {
                if(first < 0 || first >= count) continue;
                high |= samples[first];
                low |= ~samples[first];
            }
            CHECK(
                wave.high[x] == high && wave.low[x] == low,
                "zoom %d left %d x %d",
                zoom,
                (int)left,
                x);
        }
    }

    for(int i = 0; i < 300; i++) {
        const uint8_t channel = rnd(11);
        const uint32_t at = rnd(count);
        const uint16_t bit = 1 << channel;
        uint32_t edge;
        if(bench_wave_edge(capture, channel, at, true, &edge)) {
            uint32_t want = at + 1;
            while(!((samples[want] ^ samples[want - 1]) & bit))
                want++;
            CHECK(edge == want, "%u: %u %u", at, edge, want);
        }
        if(bench_wave_edge(capture, channel, at, false, &edge)) {
            uint32_t want = at - 1;
            while(!((samples[want] ^ samples[want - 1]) & bit))
                want--;
            CHECK(edge == want, "%u: %u %u", at, edge, want);
        }
    }
    bench_capture_clear(&maker.capture);

    // What the link must never bring, but might
    BenchCapture bad = {0};
    const uint8_t cut[] = {1, 0, 0x80};
    const uint8_t zero[] = {1, 0, 0};
    const uint8_t endless[] = {1, 0, 0x80, 0x80, 0x80, 0x80, 0x80, 0x01};
    CHECK(!bench_capture_append(&bad, cut, 1) && !bench_capture_append(&bad, cut, 3));
    CHECK(!bench_capture_append(&bad, zero, 3) && !bench_capture_append(&bad, endless, 8));
    CHECK(bad.part_count == 0 && bad.samples == 0);
    bench_wave_render(&bad, 0, 0, &wave);
    CHECK(wave.high[0] == 0 && wave.low[0] == 0);
}

static void test_measure(void) {
    static Maker maker;
    maker_begin(&maker, 1000000, 1);
    for(int i = 0; i < 100; i++) {
        maker_sink(&maker, 2, 750);
        maker_sink(&maker, 3, 100);
        maker_sink(&maker, 1, 150);
    }
    maker_end(&maker);
    BenchPeriod period;
    CHECK(bench_wave_measure(&maker.capture, 0, 5000, &period));
    CHECK(period.start == 4750 && period.high == 250 && period.period == 1000, "%u", period.start);
    CHECK(bench_wave_measure(&maker.capture, 0, 0, &period) && period.start == 750);
    CHECK(!bench_wave_measure(&maker.capture, 0, 99900, &period));
    CHECK(!bench_wave_measure(&maker.capture, 5, 5000, &period));
    CHECK(bench_wave_fit(100000) == 10 && bench_wave_fit(5) == -4);
    bench_capture_clear(&maker.capture);

    char text[24];
    static const struct {
        int64_t samples;
        uint32_t rate;
        const char* text;
    } times[] = {
        {0, 1000000, "0 ns"},
        {1, 1000000, "1 us"},
        {-1500, 1000000, "-1.5 ms"},
        {1, 126000000, "7.936 ns"},
        {123456, 1000000, "123.4 ms"},
        {60, 1, "60 s"},
        {4294967295u, 200, "21474836 s"},
        {12345, 10000000, "1.234 ms"},
        {5, 4000000, "1.25 us"},
    };
    for(size_t i = 0; i < sizeof(times) / sizeof(times[0]); i++) {
        bench_format_time(text, sizeof(text), times[i].samples, times[i].rate);
        CHECK(!strcmp(text, times[i].text), "%s: %s", times[i].text, text);
    }
    static const struct {
        uint32_t rate;
        const char* text;
    } rates[] = {
        {50, "50 Hz"},
        {9600, "9.6 kHz"},
        {1000000, "1 MHz"},
        {115200, "115.2 kHz"},
        {126000000, "126 MHz"}};
    for(size_t i = 0; i < sizeof(rates) / sizeof(rates[0]); i++) {
        bench_format_rate(text, sizeof(text), rates[i].rate);
        CHECK(!strcmp(text, rates[i].text), "%s: %s", rates[i].text, text);
    }
}

// ---- decoders ------------------------------------------------------------

typedef struct {
    const BenchCapture* capture;
    BenchReader reader;
} Source;

static bool source_next(void* context, uint32_t* start, uint32_t* count, uint16_t* value) {
    Source* source = context;
    BenchSpan span;
    if(!bench_reader_next(&source->reader, &span)) return false;
    *start = span.start;
    *count = span.count;
    *value = span.value;
    return true;
}
static void source_rewind(void* context) {
    Source* source = context;
    bench_reader_seek(&source->reader, source->capture, 0);
}

static BenchNote notes[4096];
static size_t note_count;
static bool take_note(void* context, const BenchNote* note) {
    (void)context;
    if(note_count) CHECK(note->start >= notes[note_count - 1].start);
    CHECK(note->end >= note->start);
    if(note_count == 4096) return false;
    notes[note_count++] = *note;
    return true;
}

static char listing[4096]; // all notes in brief, with spaces in between
static const char* decode(
    const FlipperAppPluginDescriptor* descriptor,
    const BenchCapture* capture,
    const uint8_t inputs[4],
    const uint8_t options[5]) {
    CHECK(!strcmp(descriptor->appid, BENCH_DECODER_APP_ID));
    CHECK(descriptor->ep_api_version == BENCH_DECODER_API_VERSION);
    const BenchDecoder* decoder = descriptor->entry_point;
    Source source = {.capture = capture};
    BenchDecoderJob job = {
        .rate = capture->rate,
        .source = &source,
        .next = source_next,
        .rewind = source_rewind,
        .note = take_note,
    };
    memcpy(job.inputs, inputs, 4);
    memcpy(job.options, options, 5);
    note_count = 0;
    const char* error = decoder->decode(&job);
    listing[0] = 0;
    size_t used = 0;
    for(size_t i = 0; i < note_count; i++) {
        char text[32];
        decoder->format(&notes[i], false, text, sizeof(text));
        decoder->format(&notes[i], true, text, sizeof(text));
        if(used + strlen(text) + 2 < sizeof(listing)) {
            used += sprintf(listing + used, "%s%s", used ? " " : "", text);
        }
    }
    return error;
}
#define NONE BENCH_DECODER_NO_CHANNEL

static void test_uart(void) {
    static Maker maker;
    static const uint32_t speeds[] = {1200, 9600, 115200, 250000, 1000000};
    static const uint8_t options_of[] = {1, 4, 9, 0, 13};
    for(int i = 0; i < 60; i++) {
        const int speed = rnd(5);
        const int parity = rnd(3);
        BenchSynthUart uart = {
            .tx = rnd(11),
            .baud = speeds[speed],
            .data_bits = 8 - rnd(2),
            .parity = "NEO"[parity],
            .stop_bits = 1 + rnd(2),
            .inverted = rnd(2),
        };
        const uint32_t rate = uart.baud * (4 + rnd(20)) + rnd(uart.baud / 2);
        maker_begin(&maker, rate, 1);
        maker_sink(&maker, uart.inverted ? 0 : 1 << uart.tx, 50 + rnd(1000));
        CHECK(bench_synth_uart(&uart, rate, (const uint8_t*)"Flipware#1", 10, maker_sink, &maker));
        maker_sink(&maker, uart.inverted ? 0 : 1 << uart.tx, 100);
        maker_end(&maker);
        const bool automatic = rnd(2);
        const uint8_t options[5] = {
            automatic ? 0 : options_of[speed], 8 - uart.data_bits, parity, uart.inverted};
        const char* error = decode(
            bench_uart_ep(), &maker.capture, (uint8_t[]){uart.tx, NONE, NONE, NONE}, options);
        CHECK(
            !error && !strcmp(listing, "F l i p w a r e # 1"),
            "%u baud at %u, %d%c%d%s: %s",
            uart.baud,
            rate,
            uart.data_bits,
            uart.parity,
            uart.stop_bits,
            automatic ? " auto" : "",
            error ? error : listing);
        for(size_t n = 0; n < note_count; n++)
            CHECK(!(notes[n].flags & BENCH_NOTE_ERROR));
        bench_capture_clear(&maker.capture);
    }

    // The wrong parity is noticed, and so is a break.
    BenchSynthUart uart = {.baud = 9600, .data_bits = 8, .parity = 'E', .stop_bits = 1};
    maker_begin(&maker, 96000, 1);
    maker_sink(&maker, 1, 100);
    bench_synth_uart(&uart, 96000, (const uint8_t*)"a", 1, maker_sink, &maker);
    maker_sink(&maker, 0, 400);
    maker_sink(&maker, 1, 100);
    bench_synth_uart(&uart, 96000, (const uint8_t*)"b", 1, maker_sink, &maker);
    maker_sink(&maker, 1, 100);
    maker_end(&maker);
    const uint8_t odd[5] = {4, 0, 2, 0};
    CHECK(!decode(bench_uart_ep(), &maker.capture, (uint8_t[]){0, NONE, NONE, NONE}, odd));
    CHECK(!strcmp(listing, "a 00 b"), "%s", listing);
    CHECK(
        note_count == 3 && notes[0].flags == 0x81 && (notes[1].flags & 2) &&
        notes[2].flags == 0x81);
    const uint8_t fast[5] = {9, 0, 0, 0};
    CHECK(decode(bench_uart_ep(), &maker.capture, (uint8_t[]){0, NONE, NONE, NONE}, fast));
    CHECK(decode(
        bench_uart_ep(), &maker.capture, (uint8_t[]){5, NONE, NONE, NONE}, (uint8_t[5]){0}));
    bench_capture_clear(&maker.capture);
}

static uint32_t late; // samples that the capture misses
static bool late_sink(void* context, uint16_t value, uint32_t count) {
    const uint32_t missed = count < late ? count : late;
    late -= missed;
    return count == missed || maker_sink(context, value, count - missed);
}

// A capture that starts in the middle of a text: nothing wrong is made of it.
static void test_uart_late(void) {
    static Maker maker;
    const BenchSynthUart uart = {.baud = 9600, .data_bits = 8, .parity = 'N', .stop_bits = 1};
    const uint8_t* text = (const uint8_t*)"Hello, Flipper";
    for(uint32_t from = 0; from < 1400; from += 7) {
        maker_begin(&maker, 96000, 1);
        if(!from) maker_sink(&maker, 1, 20);
        late = from;
        bench_synth_uart(&uart, 96000, text, 14, late_sink, &maker);
        maker_sink(&maker, 1, 150);
        bench_synth_uart(&uart, 96000, text, 14, maker_sink, &maker);
        maker_sink(&maker, 1, 150);
        maker_end(&maker);
        const uint8_t options[5] = {4, 0, 0, 0};
        CHECK(!decode(bench_uart_ep(), &maker.capture, (uint8_t[]){0, NONE, NONE, NONE}, options));
        const size_t length = strlen(listing);
        const char* whole = "H e l l o , 20 F l i p p e r";
        CHECK(
            length >= strlen(whole) && !strcmp(listing + length - strlen(whole), whole),
            "from %u: %s",
            from,
            listing);
        for(size_t n = 0; n < note_count; n++)
            CHECK(!notes[n].flags, "from %u: %s", from, listing);
        if(from < 5) CHECK(length == 2 * strlen(whole) + 1, "%s", listing);
        bench_capture_clear(&maker.capture);
    }
}

static void test_i2c(void) {
    static Maker maker;
    maker_begin(&maker, 1600000, 4);
    BenchSynthI2c i2c = {.scl = 3, .sda = 9, .address = 0x3C};
    const uint8_t bytes[] = {0x00, 0xA5, 0xFF};
    bench_synth_i2c(&i2c, bytes, 3, maker_sink, &maker);
    i2c.read = true;
    bench_synth_i2c(&i2c, bytes + 1, 1, maker_sink, &maker);
    i2c.address = 0x50;
    i2c.nack = true;
    bench_synth_i2c(&i2c, NULL, 0, maker_sink, &maker);
    maker_end(&maker);
    const uint8_t none[5] = {0};
    CHECK(!decode(bench_i2c_ep(), &maker.capture, (uint8_t[]){3, 9, NONE, NONE}, none));
    CHECK(!strcmp(listing, "S 3Cw 00 A5 FF P S 3Cr A5! P S 50r! P"), "%s", listing);
    CHECK(decode(bench_i2c_ep(), &maker.capture, (uint8_t[]){3, 3, NONE, NONE}, none));
    bench_capture_clear(&maker.capture);
}

static void test_spi(void) {
    static Maker maker;
    for(uint8_t mode = 0; mode < 4; mode++) {
        for(uint8_t order = 0; order < 2; order++) {
            maker_begin(&maker, 8000000, 1 + rnd(5));
            const BenchSynthSpi spi = {
                .sck = 0, .mosi = 1, .cs = 2, .mode = mode, .lsb_first = order};
            const uint8_t bytes[] = {0x9F, 0x00, 0x81};
            bench_synth_spi(&spi, bytes, 3, maker_sink, &maker);
            // Not selected: must not count
            maker_sink(&maker, 4 | 1, 5);
            maker_sink(&maker, 4, 5);
            maker_sink(&maker, 4 | 1, 5);
            maker_sink(&maker, 4 | (mode & 2 ? 1 : 0), 5);
            bench_synth_spi(&spi, bytes, 1, maker_sink, &maker);
            maker_end(&maker);
            const uint8_t options[5] = {mode, order, 0};
            CHECK(!decode(bench_spi_ep(), &maker.capture, (uint8_t[]){0, 1, NONE, 2}, options));
            CHECK(!strcmp(listing, "9F 00 81 9F"), "mode %d order %d: %s", mode, order, listing);
            CHECK(!decode(bench_spi_ep(), &maker.capture, (uint8_t[]){0, 1, 5, 2}, options));
            CHECK(!strcmp(listing, "9F/00 00/00 81/00 9F/00"), "%s", listing);
            CHECK(decode(bench_spi_ep(), &maker.capture, (uint8_t[]){0, NONE, NONE, 2}, options));
            CHECK(decode(bench_spi_ep(), &maker.capture, (uint8_t[]){0, 0, NONE, 2}, options));
            bench_capture_clear(&maker.capture);
        }
    }
}

static void one_wire_byte(Maker* maker, uint8_t byte) {
    for(int bit = 0; bit < 8; bit++) {
        const uint32_t low = byte >> bit & 1 ? 6 : 60;
        maker_sink(maker, 0, low);
        maker_sink(maker, 1, 70 - low);
    }
}

static void test_one_wire(void) {
    static Maker maker;
    maker_begin(&maker, 1000000, 1);
    maker_sink(&maker, 1, 500);
    maker_sink(&maker, 0, 480);
    maker_sink(&maker, 1, 30);
    maker_sink(&maker, 0, 110);
    maker_sink(&maker, 1, 400);
    one_wire_byte(&maker, 0xCC);
    maker_sink(&maker, 1, 40);
    one_wire_byte(&maker, 0x44);
    maker_sink(&maker, 1, 5000);
    maker_sink(&maker, 0, 480);
    maker_sink(&maker, 1, 480);
    one_wire_byte(&maker, 0x33);
    maker_end(&maker);
    CHECK(!decode(
        bench_one_wire_ep(), &maker.capture, (uint8_t[]){0, NONE, NONE, NONE}, (uint8_t[5]){0}));
    CHECK(!strcmp(listing, "RST CC 44 RST? 33"), "%s", listing);
    char text[24];
    ((const BenchDecoder*)bench_one_wire_ep()->entry_point)->format(&notes[1], false, text, 24);
    CHECK(!strcmp(text, "CC Skip ROM"), "%s", text);
    maker.capture.rate = 100000;
    CHECK(decode(
        bench_one_wire_ep(), &maker.capture, (uint8_t[]){0, NONE, NONE, NONE}, (uint8_t[5]){0}));
    bench_capture_clear(&maker.capture);
}

// Decoders must stand anything on their inputs.
static void test_noise(void) {
    const FlipperAppPluginDescriptor* all[] = {
        bench_uart_ep(), bench_i2c_ep(), bench_spi_ep(), bench_one_wire_ep()};
    static Maker maker;
    for(int round = 0; round < 200; round++) {
        maker_begin(&maker, 1000 + rnd(4000000), 1);
        const uint32_t longest = 1 + rnd(200);
        for(int i = 0; i < 3000; i++)
            maker_sink(&maker, rnd(0x800), 1 + rnd(longest));
        maker_end(&maker);
        for(int i = 0; i < 4; i++) {
            const BenchDecoder* decoder = all[i]->entry_point;
            uint8_t inputs[4] = {NONE, NONE, NONE, NONE}, options[5] = {0};
            for(int n = 0; n < decoder->input_count; n++) {
                inputs[n] = decoder->inputs[n].optional && !rnd(3) ? NONE : rnd(11);
            }
            for(int n = 0; n < decoder->option_count; n++)
                options[n] = rnd(decoder->options[n].count);
            decode(all[i], &maker.capture, inputs, options);
        }
        bench_capture_clear(&maker.capture);
    }
}

// ---- files ----------------------------------------------------------------

typedef struct {
    char text[4000];
    size_t size;
    size_t limit;
} File;

static bool file_write(void* context, const char* text, size_t size) {
    File* file = context;
    if(file->size + size > file->limit) return false;
    memcpy(file->text + file->size, text, size);
    file->size += size;
    file->text[file->size] = '\0';
    return true;
}

static void test_vcd(void) {
    static const char* const names[] = {
        "16", "17", "22", "23", "26", "27", "28", "29", "21", "24", "25"};
    // 5 samples low, 40 high, then both change; the third channel wasn't captured.
    static const uint8_t runs[] = {
        0x00 | 0x00, 5 << 3, 0x05, 0x00, 40, 0x02, 1 << 3, 0x06, 1 << 3};
    static const struct {
        uint32_t rate;
        const char* timescale;
        const char* times[4];
    } cases[] = {
        {1000, "1ms", {"#0", "#5", "#45", "#47"}},
        {100000, "10us", {"#0", "#5", "#45", "#47"}},
        {200000, "1us", {"#0", "#25", "#225", "#235"}},
        {21000000, "1ns", {"#0", "#238", "#2143", "#2238"}},
        {126000000, "100ps", {"#0", "#397", "#3571", "#3730"}},
    };
    BenchCapture capture = {0};
    CHECK(bench_capture_append(&capture, runs, sizeof(runs)));
    CHECK(capture.samples == 47);
    capture.channels = 0x3;
    for(size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        static File file;
        file = (File){.limit = sizeof(file.text) - 1};
        capture.rate = cases[i].rate;
        CHECK(bench_vcd_write(&capture, names, file_write, &file));
        char expected[400];
        snprintf(
            expected,
            sizeof(expected),
            "$timescale %s $end\n$scope module vgm $end\n"
            "$var wire 1 A GPIO16 $end\n$var wire 1 B GPIO17 $end\n"
            "$upscope $end\n$enddefinitions $end\n"
            "%s 0A 0B\n%s 1A\n%s 0A 1B\n%s\n",
            cases[i].timescale,
            cases[i].times[0],
            cases[i].times[1],
            cases[i].times[2],
            cases[i].times[3]);
        CHECK(!strcmp(file.text, expected), "rate %u:\n%s", cases[i].rate, file.text);
        file = (File){.limit = 100};
        CHECK(!bench_vcd_write(&capture, names, file_write, &file));
    }
    bench_capture_clear(&capture);
}

int main(void) {
    test_capture();
    test_measure();
    test_uart();
    test_uart_late();
    test_i2c();
    test_spi();
    test_one_wire();
    test_noise();
    test_vcd();
    printf("%d checks, %d failures\n", checks, failures);
    return failures != 0;
}
