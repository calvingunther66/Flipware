#define _POSIX_C_SOURCE 200809L

#include <assert.h>
#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <furi.h>
#include <gui/canvas_i.h>
#include <gui/elements.h>
#include <momentum/asset_packs_i.h>
#include <momentum/settings.h>

/* Globals expected by canvas.c / elements.c */
MomentumSettings momentum_settings = {.scroll_marquee = false};
AssetPacks* asset_packs = NULL;

void u8g2_ClearBuffer(u8g2_t* u8g2) {
    (void)u8g2;
}
void u8g2_FillBuffer(u8g2_t* u8g2) {
    (void)u8g2;
}
void u8g2_SetDrawColor(u8g2_t* u8g2, uint8_t color_index) {
    (void)u8g2;
    (void)color_index;
}

/* u8g2_GetGlyphWidth lookup counter hook */
static uint64_t g_glyph_lookup_count = 0;

void test_on_glyph_lookup(void) {
    g_glyph_lookup_count++;
}

/* FuriString heap allocation instrumentation */
static uint64_t g_furi_string_allocs = 0;
static uint64_t g_furi_string_frees = 0;

extern FuriString* __real_furi_string_alloc(void);
extern FuriString* __real_furi_string_alloc_set(const FuriString* source);
extern FuriString* __real_furi_string_alloc_set_str(const char cstr_source[]);
extern FuriString* __real_furi_string_alloc_vprintf(const char format[], va_list args);
extern void __real_furi_string_free(FuriString* string);

FuriString* __wrap_furi_string_alloc(void) {
    g_furi_string_allocs++;
    return __real_furi_string_alloc();
}

FuriString* __wrap_furi_string_alloc_set(const FuriString* source) {
    g_furi_string_allocs++;
    return __real_furi_string_alloc_set(source);
}

FuriString* __wrap_furi_string_alloc_set_str(const char cstr_source[]) {
    g_furi_string_allocs++;
    return __real_furi_string_alloc_set_str(cstr_source);
}

FuriString* __wrap_furi_string_alloc_printf(const char format[], ...) {
    g_furi_string_allocs++;
    va_list args;
    va_start(args, format);
    FuriString* result = furi_string_alloc_vprintf(format, args);
    va_end(args);
    return result;
}

void __wrap_furi_string_free(FuriString* string) {
    g_furi_string_frees++;
    __real_furi_string_free(string);
}

/* Captured draw calls for multiline text verification */
#define MAX_CAPTURED_DRAWS 64

typedef struct {
    int32_t x;
    int32_t y;
    Align horizontal;
    Align vertical;
    char text[256];
} CapturedDraw;

typedef struct {
    size_t count;
    CapturedDraw items[MAX_CAPTURED_DRAWS];
} DrawLog;

static DrawLog g_draw_log;

static void draw_log_reset(void) {
    g_draw_log.count = 0;
}

void __wrap_canvas_draw_str_aligned(
    Canvas* canvas,
    int32_t x,
    int32_t y,
    Align horizontal,
    Align vertical,
    const char* str) {
    (void)canvas;
    assert(g_draw_log.count < MAX_CAPTURED_DRAWS);
    CapturedDraw* d = &g_draw_log.items[g_draw_log.count++];
    d->x = x;
    d->y = y;
    d->horizontal = horizontal;
    d->vertical = vertical;
    snprintf(d->text, sizeof(d->text), "%s", str ? str : "");
}

/* Previous implementation for exact-equivalence testing and benchmarking */
static size_t legacy_elements_get_max_chars_to_fit(
    Canvas* canvas,
    Align horizontal,
    const char* text,
    int32_t x) {
    const char* end = strchr(text, '\n');
    if(end == NULL) {
        end = text + strlen(text);
    }
    size_t text_size = (size_t)(end - text);
    FuriString* str = furi_string_alloc_set_str(text);
    furi_string_left(str, text_size);
    size_t result = 0;

    size_t len_px = canvas_string_width(canvas, furi_string_get_cstr(str));
    size_t px_left = 0;
    if(horizontal == AlignCenter) {
        if(x > (int32_t)(canvas_width(canvas) / 2)) {
            px_left = (canvas_width(canvas) - (size_t)x) * 2;
        } else {
            px_left = (size_t)x * 2;
        }
    } else if(horizontal == AlignLeft) {
        px_left = canvas_width(canvas) - (size_t)x;
    } else if(horizontal == AlignRight) {
        px_left = (size_t)x;
    } else {
        furi_crash();
    }

    if(len_px > px_left) {
        size_t excess_symbols_approximately =
            (size_t)ceilf((float)(len_px - px_left) / ((float)len_px / (float)text_size));
        if(excess_symbols_approximately > 0) {
            excess_symbols_approximately = MAX(excess_symbols_approximately, 5u);
            result = text_size - excess_symbols_approximately - 1;
        } else {
            result = text_size;
        }
    } else {
        result = text_size;
    }

    furi_string_free(str);
    return result;
}

static void legacy_elements_multiline_text_aligned(
    Canvas* canvas,
    int32_t x,
    int32_t y,
    Align horizontal,
    Align vertical,
    const char* text) {
    furi_check(canvas);
    furi_check(text);

    size_t lines_count = 0;
    size_t font_height = canvas_current_font_height(canvas);
    FuriString* line;

    for(const char* start = text; start[0];) {
        size_t chars_fit = legacy_elements_get_max_chars_to_fit(canvas, horizontal, start, x);
        ++lines_count;
        start += chars_fit;
        start += start[0] == '\n' ? 1 : 0;
    }

    if(vertical == AlignBottom) {
        y -= (int32_t)(font_height * (lines_count - 1));
    } else if(vertical == AlignCenter) {
        y -= (int32_t)((font_height * (lines_count - 1)) / 2);
    }

    for(const char* start = text; start[0];) {
        size_t chars_fit = legacy_elements_get_max_chars_to_fit(canvas, horizontal, start, x);

        if((start[chars_fit] == '\n') || (start[chars_fit] == 0)) {
            line = furi_string_alloc_printf("%.*s", (int)chars_fit, start);
        } else if(((size_t)y + font_height) > canvas_height(canvas)) {
            line = furi_string_alloc_printf("%.*s...\n", (int)chars_fit, start);
        } else {
            chars_fit -= 1;
            line = furi_string_alloc_printf("%.*s-\n", (int)chars_fit, start);
        }
        canvas_draw_str_aligned(canvas, x, y, horizontal, vertical, furi_string_get_cstr(line));
        furi_string_free(line);
        y += (int32_t)font_height;
        if(y > (int32_t)canvas_height(canvas)) {
            break;
        }

        start += chars_fit;
        start += start[0] == '\n' ? 1 : 0;
    }
}

static double elapsed_ns(struct timespec a, struct timespec b) {
    return (double)(b.tv_sec - a.tv_sec) * 1e9 + (double)(b.tv_nsec - a.tv_nsec);
}

static void init_test_canvas(Canvas* canvas) {
    memset(canvas, 0, sizeof(*canvas));
    canvas->width = 128;
    canvas->height = 64;
    canvas_set_font(canvas, FontSecondary);
}

static void test_canvas_string_width_n_equivalence(Canvas* canvas) {
    const Font builtin_fonts[] = {
        FontPrimary,
        FontSecondary,
        FontKeyboard,
        FontBigNumbers,
        FontBatteryPercent,
    };
    const uint8_t* custom_fonts[] = {
        u8g2_font_helvB08_tf,
        u8g2_font_6x12_t_cyrillic,
    };
    const char* samples[] = {
        "",
        "\n",
        "\n\n",
        "\nhello",
        "A",
        "W",
        "   ",
        "a   ",
        "  leading and trailing  ",
        "Hello, world!",
        "abc\ndef\nghi",
        "0123456789:.-",
        "iiiiiWWWWWiiiiiWWWWW",
        "Caf\xC3\xA9 r\xC3\xA9sum\xC3\xA9 na\xC3\xAFve",
        "\xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82 \xD0\xBC\xD0\xB8\xD1\x80!",
        "abc\xC3\xA9"
        "def\xE2\x82\xAC"
        "ghi\xF0\x9F\x98\x80"
        "xyz",
        "\xC3\xA9\n\xD0\x9F\xD1\x80",
    };

    size_t checks = 0;
    const size_t total_fonts = (sizeof(builtin_fonts) / sizeof(builtin_fonts[0])) +
                               (sizeof(custom_fonts) / sizeof(custom_fonts[0]));

    for(size_t fi = 0; fi < total_fonts; fi++) {
        if(fi < sizeof(builtin_fonts) / sizeof(builtin_fonts[0])) {
            canvas_set_font(canvas, builtin_fonts[fi]);
        } else {
            canvas_set_custom_u8g2_font(
                canvas, custom_fonts[fi - sizeof(builtin_fonts) / sizeof(builtin_fonts[0])]);
        }

        /* NULL and empty-slice edge cases */
        assert(canvas_string_width_n(canvas, NULL, 0) == 0);
        assert(canvas_string_width_n(canvas, NULL, 10) == 0);
        assert(canvas_string_width_n(canvas, "", 0) == 0);
        assert(canvas_string_width_n(canvas, "", 5) == 0);
        checks += 4;

        for(size_t si = 0; si < sizeof(samples) / sizeof(samples[0]); si++) {
            const char* s = samples[si];
            const size_t slen = strlen(s);

            for(size_t len = 0; len <= slen + 2; len++) {
                const size_t copy_len = len < slen ? len : slen;
                char prefix[256];
                assert(copy_len < sizeof(prefix));
                if(copy_len > 0) {
                    memcpy(prefix, s, copy_len);
                }
                prefix[copy_len] = '\0';

                const uint16_t got = canvas_string_width_n(canvas, s, len);
                const uint16_t expected = canvas_string_width(canvas, prefix);
                if(got != expected) {
                    fprintf(
                        stderr,
                        "FAIL canvas_string_width_n font=%zu sample=%zu len=%zu: got=%u expected=%u\n",
                        fi,
                        si,
                        len,
                        got,
                        expected);
                    abort();
                }
                checks++;
            }
        }
    }

    printf("PASS test_canvas_string_width_n_equivalence (%zu checks)\n", checks);
}

static void
    assert_draw_logs_equal(const DrawLog* got, const DrawLog* expected, const char* context_label) {
    if(got->count != expected->count) {
        fprintf(
            stderr,
            "FAIL %s: draw count mismatch got=%zu expected=%zu\n",
            context_label,
            got->count,
            expected->count);
        abort();
    }
    for(size_t i = 0; i < got->count; i++) {
        const CapturedDraw* a = &got->items[i];
        const CapturedDraw* b = &expected->items[i];
        if(a->x != b->x || a->y != b->y || a->horizontal != b->horizontal ||
           a->vertical != b->vertical || strcmp(a->text, b->text) != 0) {
            fprintf(
                stderr,
                "FAIL %s line %zu:\n"
                "  got:      (%d,%d) h=%d v=%d \"%s\"\n"
                "  expected: (%d,%d) h=%d v=%d \"%s\"\n",
                context_label,
                i,
                a->x,
                a->y,
                a->horizontal,
                a->vertical,
                a->text,
                b->x,
                b->y,
                b->horizontal,
                b->vertical,
                b->text);
            abort();
        }
    }
}

static void test_multiline_text_aligned_equivalence(Canvas* canvas) {
    const Font fonts[] = {
        FontPrimary,
        FontSecondary,
        FontKeyboard,
        FontBatteryPercent,
    };
    const Align horizontals[] = {AlignLeft, AlignCenter, AlignRight};
    const Align verticals[] = {AlignTop, AlignCenter, AlignBottom};

    /* Oversized lines (> 64 bytes per line) using zero-width/non-printable UTF-8 sequences
     * that fit horizontally on a single line so chars_fit >= 64 triggers the FuriString fallback. */
    const char* oversized_multi =
        "\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B"
        "\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B"
        "\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B"
        "line1\n"
        "\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B"
        "\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B"
        "\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B"
        "line2\n"
        "\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B"
        "\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B"
        "\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B\xE2\x80\x8B"
        "line3";

    const char* samples[] = {
        "",
        "\n",
        "\n\n",
        "\n\n\n",
        "Single line",
        "Line 1\nLine 2\nLine 3",
        "Line 1\n\nLine 3\n",
        "This is a long sentence that must wrap across multiple lines on a 128px screen.",
        "First line wraps because it is quite long for the Flipper display\nSecond line also wraps across the width of the screen nicely\nThird line\nFourth line\nFifth line\nSixth line\nSeventh line",
        oversized_multi,
    };

    const int32_t xs[] = {0, 10, 64, 118, 128};
    const int32_t ys[] = {0, 10, 32, 54, 60};

    size_t checks = 0;
    for(size_t fi = 0; fi < sizeof(fonts) / sizeof(fonts[0]); fi++) {
        canvas_set_font(canvas, fonts[fi]);
        for(size_t hi = 0; hi < sizeof(horizontals) / sizeof(horizontals[0]); hi++) {
            const Align h = horizontals[hi];
            for(size_t xi = 0; xi < sizeof(xs) / sizeof(xs[0]); xi++) {
                const int32_t x = xs[xi];
                /* Skip degenerate zero-width anchors that would underflow legacy ceilf */
                if((h == AlignLeft && x >= 118) || (h == AlignRight && x <= 10) ||
                   (h == AlignCenter && (x <= 10 || x >= 118))) {
                    continue;
                }
                for(size_t vi = 0; vi < sizeof(verticals) / sizeof(verticals[0]); vi++) {
                    const Align v = verticals[vi];
                    for(size_t yi = 0; yi < sizeof(ys) / sizeof(ys[0]); yi++) {
                        const int32_t y = ys[yi];
                        for(size_t si = 0; si < sizeof(samples) / sizeof(samples[0]); si++) {
                            draw_log_reset();
                            elements_multiline_text_aligned(canvas, x, y, h, v, samples[si]);
                            DrawLog log_new = g_draw_log;

                            draw_log_reset();
                            legacy_elements_multiline_text_aligned(
                                canvas, x, y, h, v, samples[si]);
                            DrawLog log_old = g_draw_log;

                            char label[128];
                            snprintf(
                                label,
                                sizeof(label),
                                "font=%zu h=%d v=%d (%d,%d) sample=%zu",
                                fi,
                                h,
                                v,
                                x,
                                y,
                                si);
                            assert_draw_logs_equal(&log_new, &log_old, label);
                            checks++;
                        }
                    }
                }
            }
        }
    }

    printf("PASS test_multiline_text_aligned_equivalence (%zu checks)\n", checks);
}

static void test_zero_allocations_and_oversized_fallback(Canvas* canvas) {
    canvas_set_font(canvas, FontSecondary);

    const char* standard_cases[] = {
        "",
        "\n\n",
        "Single line without newline",
        "Line one\nLine two\nLine three\nLine four",
        "This is a long paragraph that wraps onto multiple lines with dashes and eventually hits the bottom with an ellipsis on the Flipper screen.",
    };

    const Align verticals[] = {AlignTop, AlignCenter, AlignBottom};

    for(size_t vi = 0; vi < sizeof(verticals) / sizeof(verticals[0]); vi++) {
        for(size_t si = 0; si < sizeof(standard_cases) / sizeof(standard_cases[0]); si++) {
            g_furi_string_allocs = 0;
            g_furi_string_frees = 0;
            draw_log_reset();

            elements_multiline_text_aligned(
                canvas, 0, 10, AlignLeft, verticals[vi], standard_cases[si]);

            assert(g_furi_string_allocs == 0);
            assert(g_furi_string_frees == 0);
        }
    }

    /* Verify bottom ellipsis ("...\n") and dash ("-\n") paths explicitly with 0 allocations */
    g_furi_string_allocs = 0;
    g_furi_string_frees = 0;
    draw_log_reset();
    elements_multiline_text_aligned(
        canvas,
        0,
        50,
        AlignLeft,
        AlignTop,
        "A very long line that must wrap with a dash first and then truncate with an ellipsis at the bottom of the 64px screen");
    assert(g_furi_string_allocs == 0);
    assert(g_furi_string_frees == 0);
    assert(g_draw_log.count >= 2);
    assert(strstr(g_draw_log.items[0].text, "-\n") != NULL);
    assert(strstr(g_draw_log.items[1].text, "...\n") != NULL);

    /* Oversized lines (> 64 bytes each): must lazily allocate ONCE and reuse across all lines */
    char oversized[3 * 80 + 16];
    char* p = oversized;
    for(int line_idx = 0; line_idx < 3; line_idx++) {
        for(int k = 0; k < 24; k++) {
            *p++ = (char)0xE2;
            *p++ = (char)0x80;
            *p++ = (char)0x8B;
        }
        *p++ = (char)('A' + line_idx);
        if(line_idx < 2) {
            *p++ = '\n';
        }
    }
    *p = '\0';

    g_furi_string_allocs = 0;
    g_furi_string_frees = 0;
    draw_log_reset();
    elements_multiline_text_aligned(canvas, 0, 0, AlignLeft, AlignTop, oversized);
    DrawLog log_new = g_draw_log;

    assert(g_furi_string_allocs == 1);
    assert(g_furi_string_frees == 1);
    assert(log_new.count == 3);
    assert(strlen(log_new.items[0].text) == 73);
    assert(strlen(log_new.items[1].text) == 73);
    assert(strlen(log_new.items[2].text) == 73);

    draw_log_reset();
    legacy_elements_multiline_text_aligned(canvas, 0, 0, AlignLeft, AlignTop, oversized);
    assert_draw_logs_equal(&log_new, &g_draw_log, "oversized_3_lines");

    /* Oversized line hitting bottom ellipsis ("...\n") boundary (chars_fit + 4 >= 64) */
    char oversized_ellipsis[256];
    p = oversized_ellipsis;
    for(int k = 0; k < 45; k++) {
        *p++ = (char)0xE2;
        *p++ = (char)0x80;
        *p++ = (char)0x8B;
    }
    memcpy(p, "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789", 36);
    p += 36;
    *p = '\0';

    g_furi_string_allocs = 0;
    g_furi_string_frees = 0;
    draw_log_reset();
    elements_multiline_text_aligned(canvas, 0, 58, AlignLeft, AlignTop, oversized_ellipsis);
    DrawLog log_ell_new = g_draw_log;
    assert(log_ell_new.count == 1);
    assert(strstr(log_ell_new.items[0].text, "...\n") != NULL);
    assert(strlen(log_ell_new.items[0].text) >= 64);
    assert(g_furi_string_allocs == 1);
    assert(g_furi_string_frees == 1);

    draw_log_reset();
    legacy_elements_multiline_text_aligned(canvas, 0, 58, AlignLeft, AlignTop, oversized_ellipsis);
    assert_draw_logs_equal(&log_ell_new, &g_draw_log, "oversized_ellipsis");

    printf("PASS test_zero_allocations_and_oversized_fallback\n");
}

static void test_align_top_single_pass(Canvas* canvas) {
    canvas_set_font(canvas, FontSecondary);
    const char* text =
        "First line of dialog\nSecond line of dialog\nThird line of dialog\nFourth line";

    g_glyph_lookup_count = 0;
    draw_log_reset();
    legacy_elements_multiline_text_aligned(canvas, 0, 0, AlignLeft, AlignTop, text);
    const uint64_t legacy_top_lookups = g_glyph_lookup_count;

    g_glyph_lookup_count = 0;
    draw_log_reset();
    elements_multiline_text_aligned(canvas, 0, 0, AlignLeft, AlignTop, text);
    const uint64_t new_top_lookups = g_glyph_lookup_count;

    g_glyph_lookup_count = 0;
    draw_log_reset();
    elements_multiline_text_aligned(canvas, 0, 64, AlignLeft, AlignBottom, text);
    const uint64_t new_bottom_lookups = g_glyph_lookup_count;

    printf(
        "AlignTop glyph lookups: legacy=%llu, new=%llu (AlignBottom=%llu)\n",
        (unsigned long long)legacy_top_lookups,
        (unsigned long long)new_top_lookups,
        (unsigned long long)new_bottom_lookups);

    assert(new_top_lookups > 0);
    assert(new_top_lookups * 2 == legacy_top_lookups);
    assert(new_top_lookups * 2 == new_bottom_lookups);

    printf("PASS test_align_top_single_pass\n");
}

static void test_benchmark_allocations_and_frame_time(Canvas* canvas) {
    canvas_set_font(canvas, FontSecondary);
    const char* text =
        "Firmware update ready\nPress OK to install\nBattery level: 85%\nDo not disconnect USB";
    const int iters = 2000;
    struct timespec t0, t1, t2, t3;

    /* AlignTop benchmark */
    g_furi_string_allocs = 0;
    g_furi_string_frees = 0;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    for(int i = 0; i < iters; i++) {
        draw_log_reset();
        legacy_elements_multiline_text_aligned(canvas, 0, 0, AlignLeft, AlignTop, text);
    }
    clock_gettime(CLOCK_MONOTONIC, &t1);
    const uint64_t legacy_top_allocs = g_furi_string_allocs / (uint64_t)iters;

    g_furi_string_allocs = 0;
    g_furi_string_frees = 0;
    clock_gettime(CLOCK_MONOTONIC, &t2);
    for(int i = 0; i < iters; i++) {
        draw_log_reset();
        elements_multiline_text_aligned(canvas, 0, 0, AlignLeft, AlignTop, text);
    }
    clock_gettime(CLOCK_MONOTONIC, &t3);
    const uint64_t new_top_allocs = g_furi_string_allocs;

    const double legacy_top_us = elapsed_ns(t0, t1) / (1000.0 * iters);
    const double new_top_us = elapsed_ns(t2, t3) / (1000.0 * iters);

    printf(
        "benchmark AlignTop (4 lines, %d iters): legacy=%llu allocs/call %.2f us/call, "
        "new=%llu allocs/call %.2f us/call (%.2fx speedup)\n",
        iters,
        (unsigned long long)legacy_top_allocs,
        legacy_top_us,
        (unsigned long long)new_top_allocs,
        new_top_us,
        legacy_top_us / new_top_us);

    assert(legacy_top_allocs == 12); /* 4 counting + 4 drawing + 4 formatted lines */
    assert(new_top_allocs == 0);
    assert(new_top_us < legacy_top_us);

    /* AlignCenter benchmark */
    g_furi_string_allocs = 0;
    g_furi_string_frees = 0;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    for(int i = 0; i < iters; i++) {
        draw_log_reset();
        legacy_elements_multiline_text_aligned(canvas, 64, 32, AlignCenter, AlignCenter, text);
    }
    clock_gettime(CLOCK_MONOTONIC, &t1);
    const uint64_t legacy_center_allocs = g_furi_string_allocs / (uint64_t)iters;

    g_furi_string_allocs = 0;
    g_furi_string_frees = 0;
    clock_gettime(CLOCK_MONOTONIC, &t2);
    for(int i = 0; i < iters; i++) {
        draw_log_reset();
        elements_multiline_text_aligned(canvas, 64, 32, AlignCenter, AlignCenter, text);
    }
    clock_gettime(CLOCK_MONOTONIC, &t3);
    const uint64_t new_center_allocs = g_furi_string_allocs;

    const double legacy_center_us = elapsed_ns(t0, t1) / (1000.0 * iters);
    const double new_center_us = elapsed_ns(t2, t3) / (1000.0 * iters);

    printf(
        "benchmark AlignCenter (4 lines, %d iters): legacy=%llu allocs/call %.2f us/call, "
        "new=%llu allocs/call %.2f us/call (%.2fx speedup)\n",
        iters,
        (unsigned long long)legacy_center_allocs,
        legacy_center_us,
        (unsigned long long)new_center_allocs,
        new_center_us,
        legacy_center_us / new_center_us);

    assert(legacy_center_allocs == 12);
    assert(new_center_allocs == 0);
    assert(new_center_us < legacy_center_us);

    printf("PASS test_benchmark_allocations_and_frame_time\n");
}

int main(void) {
    Canvas canvas;
    init_test_canvas(&canvas);

    test_canvas_string_width_n_equivalence(&canvas);
    test_multiline_text_aligned_equivalence(&canvas);
    test_zero_allocations_and_oversized_fallback(&canvas);
    test_align_top_single_pass(&canvas);
    test_benchmark_allocations_and_frame_time(&canvas);

    printf("ALL elements_multiline_text tests passed!\n");
    return 0;
}
