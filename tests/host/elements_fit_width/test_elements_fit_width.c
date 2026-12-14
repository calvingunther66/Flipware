#define _POSIX_C_SOURCE 200809L

#include <assert.h>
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

/* Captured draw call for scrollable text line verification */
typedef struct {
    bool aligned;
    int32_t x;
    int32_t y;
    Align horizontal;
    Align vertical;
    char text[512];
} CapturedDraw;

static CapturedDraw g_last_draw;

void __wrap_canvas_draw_str(Canvas* canvas, int32_t x, int32_t y, const char* str) {
    (void)canvas;
    g_last_draw.aligned = false;
    g_last_draw.x = x;
    g_last_draw.y = y;
    g_last_draw.horizontal = AlignLeft;
    g_last_draw.vertical = AlignBottom;
    snprintf(g_last_draw.text, sizeof(g_last_draw.text), "%s", str ? str : "");
}

void __wrap_canvas_draw_str_aligned(
    Canvas* canvas,
    int32_t x,
    int32_t y,
    Align horizontal,
    Align vertical,
    const char* str) {
    (void)canvas;
    g_last_draw.aligned = true;
    g_last_draw.x = x;
    g_last_draw.y = y;
    g_last_draw.horizontal = horizontal;
    g_last_draw.vertical = vertical;
    snprintf(g_last_draw.text, sizeof(g_last_draw.text), "%s", str ? str : "");
}

/* Previous O(L^2) implementations for exact-equivalence testing and benchmarking */
static void legacy_elements_string_fit_width(Canvas* canvas, FuriString* string, size_t width) {
    furi_check(canvas);
    furi_check(string);

    size_t len_px = canvas_string_width(canvas, furi_string_get_cstr(string));
    if(len_px > width) {
        size_t ellipsis_width = canvas_string_width(canvas, "...");
        width = (width > ellipsis_width) ? (width - ellipsis_width) : 0;
        do {
            furi_string_left(string, furi_string_size(string) - 1);
            len_px = canvas_string_width(canvas, furi_string_get_cstr(string));
        } while(len_px > width);
        furi_string_cat(string, "...");
    }
}

static void legacy_elements_scrollable_text_line_centered(
    Canvas* canvas,
    int32_t x,
    int32_t y,
    size_t width,
    FuriString* string,
    size_t scroll,
    bool ellipsis,
    bool centered) {
    furi_check(canvas);
    furi_check(string);

    FuriString* line = furi_string_alloc_set(string);

    size_t len_px = canvas_string_width(canvas, furi_string_get_cstr(line));
    bool marquee = momentum_settings.scroll_marquee;
    if(len_px > width) {
        if(centered && !marquee) {
            centered = false;
            x -= width / 2;
        }

        if(ellipsis) {
            size_t ellipsis_width = canvas_string_width(canvas, "...");
            width = (width > ellipsis_width) ? (width - ellipsis_width) : 0;
        }

        size_t scroll_size = furi_string_size(line);
        size_t right_width = 0;
        for(size_t i = scroll_size - 1; i > 0; i--) {
            right_width += canvas_glyph_width(canvas, furi_string_get_char(line, i));
            if(right_width > width) break;
            scroll_size--;
            if(!scroll_size) break;
        }

        if(scroll_size) {
            if(marquee) {
                const size_t delay = 3;
                size_t total_scroll = (scroll_size * 2) + (delay * 2);
                size_t use_scroll = scroll % total_scroll;

                if(use_scroll < scroll_size) {
                    furi_string_right(line, use_scroll);
                } else if(use_scroll < (scroll_size + delay)) {
                    furi_string_right(line, scroll_size);
                } else if(use_scroll < (scroll_size * 2 + delay)) {
                    size_t reverse_pos = scroll_size - (use_scroll - (scroll_size + delay));
                    furi_string_right(line, reverse_pos);
                } else {
                    furi_string_right(line, 0);
                }
            } else {
                scroll_size += 3;
                scroll = scroll % scroll_size;
                furi_string_right(line, scroll);
            }
        }

        len_px = canvas_string_width(canvas, furi_string_get_cstr(line));
        while(len_px > width) {
            furi_string_left(line, furi_string_size(line) - 1);
            len_px = canvas_string_width(canvas, furi_string_get_cstr(line));
        }

        if(ellipsis) {
            furi_string_cat(line, "...");
        }
    }

    if(centered) {
        __wrap_canvas_draw_str_aligned(
            canvas, x, y, AlignCenter, AlignBottom, furi_string_get_cstr(line));
    } else {
        __wrap_canvas_draw_str(canvas, x, y, furi_string_get_cstr(line));
    }
    furi_string_free(line);
}

static bool is_valid_utf8(const char* s) {
    const uint8_t* p = (const uint8_t*)s;
    while(*p) {
        if(*p < 0x80) {
            p++;
        } else if((*p & 0xE0) == 0xC0) {
            if((p[1] & 0xC0) != 0x80) return false;
            p += 2;
        } else if((*p & 0xF0) == 0xE0) {
            if((p[1] & 0xC0) != 0x80 || (p[2] & 0xC0) != 0x80) return false;
            p += 3;
        } else if((*p & 0xF8) == 0xF0) {
            if((p[1] & 0xC0) != 0x80 || (p[2] & 0xC0) != 0x80 || (p[3] & 0xC0) != 0x80) {
                return false;
            }
            p += 4;
        } else {
            return false;
        }
    }
    return true;
}

static double elapsed_ns(struct timespec a, struct timespec b) {
    return (double)(b.tv_sec - a.tv_sec) * 1e9 + (double)(b.tv_nsec - a.tv_nsec);
}

static void init_test_canvas(Canvas* canvas) {
    memset(canvas, 0, sizeof(*canvas));
    canvas_set_font(canvas, FontSecondary);
}

static void test_instrumentation_active(Canvas* canvas) {
    canvas_set_font(canvas, FontSecondary);
    g_glyph_lookup_count = 0;
    uint16_t w = canvas_string_width(canvas, "abc");
    assert(w > 0);
    assert(g_glyph_lookup_count == 3);
}

static void test_fit_width_equivalence_all_builtin_fonts(Canvas* canvas) {
    const Font fonts[] = {
        FontPrimary,
        FontSecondary,
        FontKeyboard,
        FontBigNumbers,
        FontBatteryPercent,
    };
    const char* samples[] = {
        "",
        ".",
        "...",
        "A",
        "W",
        "   ",
        "  leading and trailing  ",
        "Hello, world!",
        "Hello\nWorld_ignored_after_newline",
        "0123456789:.-0123456789:.-",
        "iiiiiWWWWWiiiiiWWWWWiiiiiWWWWW",
        "very_long_firmware_filename_for_testing_single_pass_u8g2_prefix_fitting_0123456789_abcdefghij.sub",
    };

    size_t checks = 0;
    for(size_t fi = 0; fi < sizeof(fonts) / sizeof(fonts[0]); fi++) {
        canvas_set_font(canvas, fonts[fi]);
        size_t ellipsis_w = canvas_string_width(canvas, "...");

        for(size_t si = 0; si < sizeof(samples) / sizeof(samples[0]); si++) {
            for(size_t width = 0; width <= 130; width++) {
                FuriString* s_new = furi_string_alloc_set_str(samples[si]);
                FuriString* s_old = furi_string_alloc_set_str(samples[si]);

                elements_string_fit_width(canvas, s_new, width);
                legacy_elements_string_fit_width(canvas, s_old, width);

                if(furi_string_cmp(s_new, s_old) != 0) {
                    fprintf(
                        stderr,
                        "FAIL fit_width font=%zu sample=%zu width=%zu (ellipsis_w=%zu)\n"
                        "  new: \"%s\"\n"
                        "  old: \"%s\"\n",
                        fi,
                        si,
                        width,
                        ellipsis_w,
                        furi_string_get_cstr(s_new),
                        furi_string_get_cstr(s_old));
                    abort();
                }

                /* Also verify narrow-width underflow guard explicitly */
                if(width < ellipsis_w) {
                    size_t orig_w = canvas_string_width(canvas, samples[si]);
                    if(orig_w <= width) {
                        assert(strcmp(furi_string_get_cstr(s_new), samples[si]) == 0);
                    } else {
                        assert(
                            canvas_string_width(canvas, furi_string_get_cstr(s_new)) ==
                            ellipsis_w);
                    }
                }

                furi_string_free(s_new);
                furi_string_free(s_old);
                checks++;
            }
        }
    }
    printf("PASS test_fit_width_equivalence_all_builtin_fonts (%zu checks)\n", checks);
}

static void test_scrollable_equivalence_all_builtin_fonts(Canvas* canvas) {
    const Font fonts[] = {
        FontPrimary,
        FontSecondary,
        FontKeyboard,
        FontBigNumbers,
        FontBatteryPercent,
    };
    const char* samples[] = {
        "",
        "short",
        "0123456789:.-0123456789:.-",
        "very_long_firmware_filename_for_testing_single_pass_u8g2_prefix_fitting_0123456789_abcdefghij.sub",
    };
    const size_t widths[] = {0, 4, 12, 32, 64, 100, 128};

    size_t checks = 0;
    for(size_t fi = 0; fi < sizeof(fonts) / sizeof(fonts[0]); fi++) {
        canvas_set_font(canvas, fonts[fi]);
        for(size_t si = 0; si < sizeof(samples) / sizeof(samples[0]); si++) {
            FuriString* s = furi_string_alloc_set_str(samples[si]);
            for(size_t wi = 0; wi < sizeof(widths) / sizeof(widths[0]); wi++) {
                for(int marquee = 0; marquee <= 1; marquee++) {
                    momentum_settings.scroll_marquee = (marquee != 0);
                    for(int ellipsis = 0; ellipsis <= 1; ellipsis++) {
                        for(int centered = 0; centered <= 1; centered++) {
                            for(size_t scroll = 0; scroll <= 35; scroll += 5) {
                                memset(&g_last_draw, 0, sizeof(g_last_draw));
                                if(!centered) {
                                    elements_scrollable_text_line(
                                        canvas, 10, 20, widths[wi], s, scroll, ellipsis != 0);
                                } else {
                                    elements_scrollable_text_line_centered(
                                        canvas, 64, 20, widths[wi], s, scroll, ellipsis != 0, true);
                                }
                                CapturedDraw draw_new = g_last_draw;

                                memset(&g_last_draw, 0, sizeof(g_last_draw));
                                legacy_elements_scrollable_text_line_centered(
                                    canvas,
                                    centered ? 64 : 10,
                                    20,
                                    widths[wi],
                                    s,
                                    scroll,
                                    ellipsis != 0,
                                    centered != 0);
                                CapturedDraw draw_old = g_last_draw;

                                if(draw_new.aligned != draw_old.aligned ||
                                   draw_new.x != draw_old.x || draw_new.y != draw_old.y ||
                                   draw_new.horizontal != draw_old.horizontal ||
                                   draw_new.vertical != draw_old.vertical ||
                                   strcmp(draw_new.text, draw_old.text) != 0) {
                                    fprintf(
                                        stderr,
                                        "FAIL scrollable font=%zu sample=%zu width=%zu marquee=%d ellipsis=%d centered=%d scroll=%zu\n"
                                        "  new: aligned=%d (%d,%d) \"%s\"\n"
                                        "  old: aligned=%d (%d,%d) \"%s\"\n",
                                        fi,
                                        si,
                                        widths[wi],
                                        marquee,
                                        ellipsis,
                                        centered,
                                        scroll,
                                        draw_new.aligned,
                                        draw_new.x,
                                        draw_new.y,
                                        draw_new.text,
                                        draw_old.aligned,
                                        draw_old.x,
                                        draw_old.y,
                                        draw_old.text);
                                    abort();
                                }
                                checks++;
                            }
                        }
                    }
                }
            }
            furi_string_free(s);
        }
    }
    momentum_settings.scroll_marquee = false;
    printf("PASS test_scrollable_equivalence_all_builtin_fonts (%zu checks)\n", checks);
}

static void test_utf8_codepoint_boundaries(Canvas* canvas) {
    const uint8_t* utf8_fonts[] = {
        u8g2_font_helvB08_tf,
        u8g2_font_6x12_t_cyrillic,
        u8g2_font_helvB08_tr,
    };
    const char* samples[] = {
        "Caf\xC3\xA9 r\xC3\xA9sum\xC3\xA9 na\xC3\xAFve \xC3\xBC"
        "ber M\xC3\xBCnchen 0123456789",
        "\xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82 \xD0\xBC\xD0\xB8\xD1\x80! "
        "\xD0\x9F\xD1\x80\xD0\xBE\xD0\xB2\xD0\xB5\xD1\x80\xD0\xBA\xD0\xB0 "
        "\xD0\xB4\xD0\xBB\xD0\xB8\xD0\xBD\xD0\xBD\xD0\xBE\xD0\xB3\xD0\xBE "
        "\xD0\xB8\xD0\xBC\xD0\xB5\xD0\xBD\xD0\xB8 1234567890",
        "abc\xC3\xA9"
        "def\xE2\x82\xAC"
        "ghi\xF0\x9F\x98\x80"
        "jklmnopqrstuvwxyz0123456789",
    };

    size_t checks = 0;
    for(size_t fi = 0; fi < sizeof(utf8_fonts) / sizeof(utf8_fonts[0]); fi++) {
        canvas_set_custom_u8g2_font(canvas, utf8_fonts[fi]);
        size_t ellipsis_w = canvas_string_width(canvas, "...");

        for(size_t si = 0; si < sizeof(samples) / sizeof(samples[0]); si++) {
            for(size_t width = 0; width <= 130; width++) {
                FuriString* s = furi_string_alloc_set_str(samples[si]);
                elements_string_fit_width(canvas, s, width);

                const char* out = furi_string_get_cstr(s);
                if(!is_valid_utf8(out)) {
                    fprintf(
                        stderr, "FAIL UTF-8 split font=%zu sample=%zu width=%zu\n", fi, si, width);
                    abort();
                }

                if(width >= ellipsis_w) {
                    const size_t out_len = strlen(out);
                    if(strcmp(out, samples[si]) == 0) {
                        assert(canvas_string_width(canvas, out) <= width);
                    } else {
                        assert(out_len >= 3 && strcmp(out + out_len - 3, "...") == 0);
                        FuriString* prefix = furi_string_alloc_set_str(out);
                        furi_string_left(prefix, out_len - 3);
                        assert(
                            canvas_string_width(canvas, furi_string_get_cstr(prefix)) <=
                            width - ellipsis_w);
                        furi_string_free(prefix);
                    }
                }

                furi_string_free(s);
                checks++;
            }
        }
    }
    printf("PASS test_utf8_codepoint_boundaries (%zu checks)\n", checks);
}

static void test_complexity_and_benchmark(Canvas* canvas) {
    canvas_set_font(canvas, FontSecondary);

    /* 100-character filename truncated to ~20 visible characters */
    const char* name_100 =
        "very_long_flipper_zero_subghz_capture_filename_0123456789_abcdefghijklmnopqrstuvwxyz_9876543210_.sub";
    assert(strlen(name_100) == 100);

    /* Find a width that yields ~20 visible characters (including "...") */
    const size_t target_width = 100;

    FuriString* s_old = furi_string_alloc_set_str(name_100);
    g_glyph_lookup_count = 0;
    legacy_elements_string_fit_width(canvas, s_old, target_width);
    uint64_t legacy_fit_lookups = g_glyph_lookup_count;

    FuriString* s_new = furi_string_alloc_set_str(name_100);
    g_glyph_lookup_count = 0;
    elements_string_fit_width(canvas, s_new, target_width);
    uint64_t new_fit_lookups = g_glyph_lookup_count;

    assert(furi_string_cmp(s_new, s_old) == 0);
    size_t visible_chars = furi_string_size(s_new);
    printf(
        "fit_width(L=100 -> %zu visible chars, w=%zu): legacy=%llu lookups, new=%llu lookups (%.2f%% reduction)\n",
        visible_chars,
        target_width,
        (unsigned long long)legacy_fit_lookups,
        (unsigned long long)new_fit_lookups,
        100.0 * (1.0 - (double)new_fit_lookups / (double)legacy_fit_lookups));

    /* Verify >95% lookup reduction */
    assert(legacy_fit_lookups > 1000);
    assert(new_fit_lookups * 20 < legacy_fit_lookups);
    furi_string_free(s_old);
    furi_string_free(s_new);

    /* Non-quadratic regression test: L = 100 vs 200 vs 400 at fixed target_width */
    uint64_t lookups_by_len[3] = {0, 0, 0};
    const size_t lengths[3] = {100, 200, 400};
    for(size_t i = 0; i < 3; i++) {
        FuriString* s = furi_string_alloc();
        for(size_t j = 0; j < lengths[i]; j++) {
            furi_string_push_back(s, (char)('a' + (j % 26)));
        }
        g_glyph_lookup_count = 0;
        elements_string_fit_width(canvas, s, target_width);
        lookups_by_len[i] = g_glyph_lookup_count;
        furi_string_free(s);
    }
    printf(
        "non-quadratic regression fit_width: L=100 -> %llu, L=200 -> %llu, L=400 -> %llu lookups\n",
        (unsigned long long)lookups_by_len[0],
        (unsigned long long)lookups_by_len[1],
        (unsigned long long)lookups_by_len[2]);
    assert(lookups_by_len[0] == lookups_by_len[1]);
    assert(lookups_by_len[1] == lookups_by_len[2]);

    /* Scrollable text line lookup comparison */
    FuriString* s_scroll = furi_string_alloc_set_str(name_100);
    g_glyph_lookup_count = 0;
    legacy_elements_scrollable_text_line_centered(
        canvas, 0, 10, target_width, s_scroll, 0, true, false);
    uint64_t legacy_scroll_lookups = g_glyph_lookup_count;

    g_glyph_lookup_count = 0;
    elements_scrollable_text_line(canvas, 0, 10, target_width, s_scroll, 0, true);
    uint64_t new_scroll_lookups = g_glyph_lookup_count;

    printf(
        "scrollable_text_line(L=100, scroll=0, w=%zu): legacy=%llu lookups, new=%llu lookups (%.2f%% reduction)\n",
        target_width,
        (unsigned long long)legacy_scroll_lookups,
        (unsigned long long)new_scroll_lookups,
        100.0 * (1.0 - (double)new_scroll_lookups / (double)legacy_scroll_lookups));
    assert(new_scroll_lookups * 20 < legacy_scroll_lookups);

    /* Microbenchmark: 1000 iterations each */
    const int iters = 1000;
    struct timespec t0, t1, t2, t3;

    clock_gettime(CLOCK_MONOTONIC, &t0);
    for(int i = 0; i < iters; i++) {
        FuriString* tmp = furi_string_alloc_set_str(name_100);
        legacy_elements_string_fit_width(canvas, tmp, target_width);
        furi_string_free(tmp);
    }
    clock_gettime(CLOCK_MONOTONIC, &t1);

    clock_gettime(CLOCK_MONOTONIC, &t2);
    for(int i = 0; i < iters; i++) {
        FuriString* tmp = furi_string_alloc_set_str(name_100);
        elements_string_fit_width(canvas, tmp, target_width);
        furi_string_free(tmp);
    }
    clock_gettime(CLOCK_MONOTONIC, &t3);

    double legacy_us = elapsed_ns(t0, t1) / (1000.0 * iters);
    double new_us = elapsed_ns(t2, t3) / (1000.0 * iters);
    printf(
        "benchmark fit_width (L=100, %d iters): legacy=%.2f us/call, new=%.2f us/call (%.1fx speedup)\n",
        iters,
        legacy_us,
        new_us,
        legacy_us / new_us);
    assert(new_us < legacy_us);

    clock_gettime(CLOCK_MONOTONIC, &t0);
    for(int i = 0; i < iters; i++) {
        legacy_elements_scrollable_text_line_centered(
            canvas, 0, 10, target_width, s_scroll, (size_t)i, true, false);
    }
    clock_gettime(CLOCK_MONOTONIC, &t1);

    clock_gettime(CLOCK_MONOTONIC, &t2);
    for(int i = 0; i < iters; i++) {
        elements_scrollable_text_line(canvas, 0, 10, target_width, s_scroll, (size_t)i, true);
    }
    clock_gettime(CLOCK_MONOTONIC, &t3);

    double legacy_scroll_us = elapsed_ns(t0, t1) / (1000.0 * iters);
    double new_scroll_us = elapsed_ns(t2, t3) / (1000.0 * iters);
    printf(
        "benchmark scrollable_text_line (L=100, %d iters): legacy=%.2f us/call, new=%.2f us/call (%.1fx speedup)\n",
        iters,
        legacy_scroll_us,
        new_scroll_us,
        legacy_scroll_us / new_scroll_us);
    assert(new_scroll_us < legacy_scroll_us);

    furi_string_free(s_scroll);
    printf("PASS test_complexity_and_benchmark\n");
}

static void test_scroll_overflow_flag(Canvas* canvas) {
    canvas_set_font(canvas, FontSecondary);
    FuriString* short_str = furi_string_alloc_set_str("Short");
    FuriString* long_str =
        furi_string_alloc_set_str("VeryLongStringThatDefinitelyOverflowsColumnWidth");

    for(int m = 0; m < 2; m++) {
        momentum_settings.scroll_marquee = (m != 0);

        canvas_reset_scroll_overflow(canvas);
        assert(!canvas_has_scroll_overflow(canvas));

        /* Fitting string must leave scroll_overflow false */
        elements_scrollable_text_line(canvas, 0, 10, 66, short_str, 0, false);
        assert(!canvas_has_scroll_overflow(canvas));

        /* Overflowing string must set scroll_overflow true */
        elements_scrollable_text_line(canvas, 0, 10, 66, long_str, 0, false);
        assert(canvas_has_scroll_overflow(canvas));

        /* Subsequent fitting string must NOT clear scroll_overflow */
        elements_scrollable_text_line_centered(canvas, 33, 10, 66, short_str, 0, false, true);
        assert(canvas_has_scroll_overflow(canvas));

        /* Explicit reset clears scroll_overflow */
        canvas_reset_scroll_overflow(canvas);
        assert(!canvas_has_scroll_overflow(canvas));

        /* Centered overflowing string sets scroll_overflow true */
        elements_scrollable_text_line_centered(canvas, 33, 10, 37, long_str, 2, false, true);
        assert(canvas_has_scroll_overflow(canvas));

        /* canvas_reset clears scroll_overflow */
        canvas_reset(canvas);
        assert(!canvas_has_scroll_overflow(canvas));
    }

    momentum_settings.scroll_marquee = false;
    furi_string_free(short_str);
    furi_string_free(long_str);
    printf("PASS test_scroll_overflow_flag\n");
}

int main(void) {
    Canvas canvas;
    init_test_canvas(&canvas);

    test_instrumentation_active(&canvas);
    test_fit_width_equivalence_all_builtin_fonts(&canvas);
    test_scrollable_equivalence_all_builtin_fonts(&canvas);
    test_utf8_codepoint_boundaries(&canvas);
    test_complexity_and_benchmark(&canvas);
    test_scroll_overflow_flag(&canvas);

    printf("ALL elements_fit_width tests passed!\n");
    return 0;
}
