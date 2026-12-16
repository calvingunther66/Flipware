// Host regression test and benchmark for read-only cursor text wrapping in
// applications/services/gui/modules/widget_elements/widget_element_text_scroll.c.
//
// Verifies:
// - Exact output parity (line text, font, horizontal alignment, scroll_pos_total)
//   between the baseline furi_string_right implementation and the patched read-only
//   cursor implementation across all control-symbol and line-wrapping edge cases.
// - Zero furi_string_right calls and zero suffix memmove calls in the patched path.
// - model->text remains intact during formatting and is freed cleanly on element free.
// - 1,000-iteration benchmark on a 4 KB input string (205 lines at ~20 glyphs/line
//   with \e# and \ec headers) reporting memmove calls, bytes copied, and wall-clock time.

#define _POSIX_C_SOURCE 200809L

#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "widget_element_text_scroll.c"

// --- memmove and furi_string_right interposers ---

static bool g_counting = false;
static uint64_t g_memmove_calls = 0;
static uint64_t g_memmove_bytes = 0;
static uint64_t g_string_right_calls = 0;

static void counters_reset(void) {
    g_memmove_calls = 0;
    g_memmove_bytes = 0;
    g_string_right_calls = 0;
}

#ifdef WRAP_MEMMOVE
void* __real_memmove(void* dst, const void* src, size_t n);
void* __wrap_memmove(void* dst, const void* src, size_t n) {
    if(g_counting) {
        g_memmove_calls++;
        g_memmove_bytes += n;
    }
    return __real_memmove(dst, src, n);
}
#endif

void __real_furi_string_right(FuriString* v, size_t index);
void __wrap_furi_string_right(FuriString* v, size_t index) {
    if(g_counting) {
        g_string_right_calls++;
    }
    __real_furi_string_right(v, index);
}

// --- Canvas and Elements stubs ---

struct Canvas {
    Font font;
    size_t draw_calls;
    size_t scrollbar_calls;
};

static const CanvasFontParameters font_params_primary = {
    .leading_default = 11,
    .leading_min = 9,
    .height = 10,
    .descender = 2,
};

static const CanvasFontParameters font_params_secondary = {
    .leading_default = 10,
    .leading_min = 8,
    .height = 8,
    .descender = 2,
};

static const CanvasFontParameters font_params_keyboard = {
    .leading_default = 10,
    .leading_min = 9,
    .height = 9,
    .descender = 2,
};

void canvas_set_font(Canvas* canvas, Font font) {
    canvas->font = font;
}

const CanvasFontParameters* canvas_get_font_params(const Canvas* canvas, Font font) {
    UNUSED(canvas);
    switch(font) {
    case FontPrimary:
        return &font_params_primary;
    case FontKeyboard:
        return &font_params_keyboard;
    default:
        return &font_params_secondary;
    }
}

uint16_t canvas_glyph_width(Canvas* canvas, uint16_t symbol) {
    if(canvas->font == FontKeyboard) {
        return 6;
    }
    uint16_t base = (canvas->font == FontPrimary) ? 6 : 5;
    if(symbol == 'i' || symbol == 'l' || symbol == '.' || symbol == ' ') {
        return base - 2;
    }
    if(symbol == 'W' || symbol == 'M') {
        return base + 2;
    }
    return base;
}

void canvas_draw_str_aligned(
    Canvas* canvas,
    int32_t x,
    int32_t y,
    Align horizontal,
    Align vertical,
    const char* str) {
    UNUSED(x);
    UNUSED(y);
    UNUSED(horizontal);
    UNUSED(vertical);
    UNUSED(str);
    canvas->draw_calls++;
}

void elements_scrollbar_pos(
    Canvas* canvas,
    int32_t x,
    int32_t y,
    size_t height,
    size_t pos,
    size_t total) {
    UNUSED(x);
    UNUSED(y);
    UNUSED(height);
    UNUSED(pos);
    UNUSED(total);
    canvas->scrollbar_calls++;
}

// --- Baseline reference implementation (pre-patch furi_string_right logic) ---

static bool baseline_process_ctrl_symbols(TextScrollLineArray* line, FuriString* text) {
    bool processed = false;

    do {
        if(furi_string_size(text) == 0 || furi_string_get_char(text, 0) != '\e') break;
        char ctrl_symbol = (furi_string_size(text) > 1) ? furi_string_get_char(text, 1) : '\0';
        if(ctrl_symbol == 'c') {
            line->horizontal = AlignCenter;
        } else if(ctrl_symbol == 'r') {
            line->horizontal = AlignRight;
        } else if(ctrl_symbol == '#') {
            line->font = FontPrimary;
        } else if(ctrl_symbol == '*') {
            line->font = FontKeyboard;
        }
        furi_string_right(text, 2);
        processed = true;
    } while(false);

    return processed;
}

static void baseline_fill_lines(Canvas* canvas, WidgetElement* element) {
    WidgetElementTextScrollModel* model = element->model;
    TextScrollLineArray line_tmp;
    bool all_text_processed = false;
    line_tmp.text = furi_string_alloc();
    bool reached_new_line = true;
    uint16_t total_height = 0;

    while(!all_text_processed) {
        if(reached_new_line) {
            line_tmp.font = FontSecondary;
            line_tmp.horizontal = AlignLeft;
            furi_string_reset(line_tmp.text);
            while(baseline_process_ctrl_symbols(&line_tmp, model->text))
                ;
        }
        canvas_set_font(canvas, line_tmp.font);
        const CanvasFontParameters* params = canvas_get_font_params(canvas, line_tmp.font);
        total_height += params->height;
        if(total_height > model->height) {
            model->scroll_pos_total++;
        }

        uint8_t line_width = 0;
        uint16_t char_i = 0;
        while(true) {
            size_t cur_idx = char_i++;
            char next_char = (cur_idx < furi_string_size(model->text)) ?
                                 furi_string_get_char(model->text, cur_idx) :
                                 '\0';
            if(next_char == '\0') {
                furi_string_push_back(line_tmp.text, '\0');
                widget_element_text_scroll_add_line(element, &line_tmp);
                total_height += params->leading_default - params->height;
                all_text_processed = true;
                break;
            } else if(next_char == '\n') {
                furi_string_push_back(line_tmp.text, '\0');
                widget_element_text_scroll_add_line(element, &line_tmp);
                furi_string_right(model->text, char_i);
                total_height += params->leading_default - params->height;
                reached_new_line = true;
                break;
            } else {
                line_width += canvas_glyph_width(canvas, next_char);
                if(line_width > model->width) {
                    furi_string_push_back(line_tmp.text, '\0');
                    widget_element_text_scroll_add_line(element, &line_tmp);
                    furi_string_right(model->text, char_i - 1);
                    furi_string_reset(line_tmp.text);
                    total_height += params->leading_default - params->height;
                    reached_new_line = false;
                    break;
                } else {
                    furi_string_push_back(line_tmp.text, next_char);
                }
            }
        }
    }

    furi_string_free(line_tmp.text);
}

// --- Test helpers ---

static void check_case(const char* name, const char* text, uint8_t width, uint8_t height) {
    Canvas canvas = {0};

    WidgetElement* base_el = widget_element_text_scroll_create(0, 0, width, height, text);
    WidgetElement* fast_el = widget_element_text_scroll_create(0, 0, width, height, text);

    baseline_fill_lines(&canvas, base_el);

    counters_reset();
    g_counting = true;
    widget_element_text_scroll_fill_lines(&canvas, fast_el);
    g_counting = false;

    if(g_string_right_calls != 0) {
        fprintf(
            stderr,
            "FAIL [%s]: patched called furi_string_right %" PRIu64 " times\n",
            name,
            g_string_right_calls);
        exit(1);
    }
#ifdef WRAP_MEMMOVE
    if(g_memmove_calls != 0 || g_memmove_bytes != 0) {
        fprintf(
            stderr,
            "FAIL [%s]: patched called memmove %" PRIu64 " times (%" PRIu64 " bytes)\n",
            name,
            g_memmove_calls,
            g_memmove_bytes);
        exit(1);
    }
#endif

    WidgetElementTextScrollModel* base_m = base_el->model;
    WidgetElementTextScrollModel* fast_m = fast_el->model;

    // Verify model->text is unmodified by the read-only cursor
    if(strcmp(furi_string_get_cstr(fast_m->text), text) != 0) {
        fprintf(stderr, "FAIL [%s]: model->text was modified during formatting\n", name);
        exit(1);
    }

    if(base_m->scroll_pos_total != fast_m->scroll_pos_total) {
        fprintf(
            stderr,
            "FAIL [%s]: scroll_pos_total mismatch: baseline=%u patched=%u\n",
            name,
            base_m->scroll_pos_total,
            fast_m->scroll_pos_total);
        exit(1);
    }

    size_t base_n = TextScrollLineArray_size(base_m->line_array);
    size_t fast_n = TextScrollLineArray_size(fast_m->line_array);
    if(base_n != fast_n) {
        fprintf(
            stderr,
            "FAIL [%s]: line count mismatch: baseline=%zu patched=%zu\n",
            name,
            base_n,
            fast_n);
        exit(1);
    }

    for(size_t i = 0; i < base_n; i++) {
        TextScrollLineArray* bl = TextScrollLineArray_get(base_m->line_array, i);
        TextScrollLineArray* fl = TextScrollLineArray_get(fast_m->line_array, i);
        const char* bs = furi_string_get_cstr(bl->text);
        const char* fs = furi_string_get_cstr(fl->text);
        if(bl->font != fl->font || bl->horizontal != fl->horizontal || strcmp(bs, fs) != 0) {
            fprintf(
                stderr,
                "FAIL [%s] line %zu mismatch:\n"
                "  baseline: font=%d align=%d text=\"%s\"\n"
                "  patched:  font=%d align=%d text=\"%s\"\n",
                name,
                i,
                bl->font,
                bl->horizontal,
                bs,
                fl->font,
                fl->horizontal,
                fs);
            exit(1);
        }
    }

    // Exercise draw and input callbacks too so full widget lifecycle is covered
    fast_m->text_formatted = true;
    widget_element_text_scroll_draw(&canvas, fast_el);
    InputEvent down = {.key = InputKeyDown, .type = InputTypeShort};
    InputEvent up = {.key = InputKeyUp, .type = InputTypeShort};
    widget_element_text_scroll_input(&down, fast_el);
    widget_element_text_scroll_input(&up, fast_el);

    widget_element_text_scroll_free(base_el);
    widget_element_text_scroll_free(fast_el);
}

static char* build_4kb_dump(void) {
    // 205 lines at ~20 glyphs per line with \e# and \ec headers (~4 KB total)
    FuriString* s = furi_string_alloc();
    for(int i = 0; i < 205; i++) {
        if(i % 20 == 0) {
            furi_string_cat_printf(s, "\e#\ecSection %03d Header\n", i / 20);
        } else if(i % 7 == 0) {
            furi_string_cat_printf(s, "\e*0x%04X: A1 B2 C3 D4 E5 F6\n", i * 16);
        } else if(i % 5 == 0) {
            furi_string_cat_printf(s, "\erRight line %03d ok\n", i);
        } else {
            furi_string_cat_printf(s, "Line %03d: 0123456789\n", i);
        }
    }
    char* out = strdup(furi_string_get_cstr(s));
    furi_string_free(s);
    return out;
}

static double elapsed_ms(struct timespec a, struct timespec b) {
    return (double)(b.tv_sec - a.tv_sec) * 1000.0 + (double)(b.tv_nsec - a.tv_nsec) / 1e6;
}

static void run_benchmark(const char* text_4kb) {
    const int iterations = 1000;
    Canvas canvas = {0};

    // Baseline benchmark
    counters_reset();
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    for(int i = 0; i < iterations; i++) {
        WidgetElement* el = widget_element_text_scroll_create(0, 0, 128, 64, text_4kb);
        g_counting = true;
        baseline_fill_lines(&canvas, el);
        g_counting = false;
        widget_element_text_scroll_free(el);
    }
    clock_gettime(CLOCK_MONOTONIC, &t1);
    double base_ms = elapsed_ms(t0, t1);
    uint64_t base_mm_calls = g_memmove_calls / (uint64_t)iterations;
    uint64_t base_mm_bytes = g_memmove_bytes / (uint64_t)iterations;
    uint64_t base_sr_calls = g_string_right_calls / (uint64_t)iterations;

    // Patched benchmark
    counters_reset();
    clock_gettime(CLOCK_MONOTONIC, &t0);
    for(int i = 0; i < iterations; i++) {
        WidgetElement* el = widget_element_text_scroll_create(0, 0, 128, 64, text_4kb);
        g_counting = true;
        widget_element_text_scroll_fill_lines(&canvas, el);
        g_counting = false;
        widget_element_text_scroll_free(el);
    }
    clock_gettime(CLOCK_MONOTONIC, &t1);
    double fast_ms = elapsed_ms(t0, t1);
    uint64_t fast_mm_calls = g_memmove_calls;
    uint64_t fast_mm_bytes = g_memmove_bytes;
    uint64_t fast_sr_calls = g_string_right_calls;

    printf(
        "4 KB benchmark (%zu bytes, %d iterations):\n"
        "  baseline: %.2f ms | furi_string_right=%" PRIu64 "/iter | memmove=%" PRIu64
        "/iter (%" PRIu64 " B/iter)\n"
        "  patched:  %.2f ms | furi_string_right=%" PRIu64 " total | memmove=%" PRIu64
        " total (%" PRIu64 " B total)\n",
        strlen(text_4kb),
        iterations,
        base_ms,
        base_sr_calls,
        base_mm_calls,
        base_mm_bytes,
        fast_ms,
        fast_sr_calls,
        fast_mm_calls,
        fast_mm_bytes);

    if(base_sr_calls <= 200) {
        fprintf(
            stderr,
            "FAIL [bench]: expected baseline furi_string_right > 200/iter, got %" PRIu64 "\n",
            base_sr_calls);
        exit(1);
    }
    if(fast_sr_calls != 0) {
        fprintf(
            stderr,
            "FAIL [bench]: expected patched furi_string_right == 0, got %" PRIu64 "\n",
            fast_sr_calls);
        exit(1);
    }
#ifdef WRAP_MEMMOVE
    if(base_mm_calls <= 200 || base_mm_bytes < 300000) {
        fprintf(
            stderr,
            "FAIL [bench]: expected baseline memmove > 200 calls & >= 300 KB/iter, got %" PRIu64
            " calls, %" PRIu64 " B\n",
            base_mm_calls,
            base_mm_bytes);
        exit(1);
    }
    if(fast_mm_calls != 0 || fast_mm_bytes != 0) {
        fprintf(
            stderr,
            "FAIL [bench]: expected patched memmove == 0, got %" PRIu64 " calls (%" PRIu64 " B)\n",
            fast_mm_calls,
            fast_mm_bytes);
        exit(1);
    }
#endif
}

int main(void) {
    // 1. Empty text
    check_case("empty", "", 128, 64);

    // 2. Single characters and single newline
    check_case("single_char", "a", 128, 64);
    check_case("single_wide_char", "W", 128, 64);
    check_case("single_newline", "\n", 128, 64);

    // 3. Exact-width line (width=128 -> model->width=124; 'a' is 5px: 24*'a'=120px + 'i'(3px)=123,
    //    or 24*'a'(120) + 4px? With width=124 -> model->width=120: 24*'a' = exactly 120px)
    check_case("exact_width_fit", "aaaaaaaaaaaaaaaaaaaaaaaa", 124, 64);
    check_case("exact_width_plus_one", "aaaaaaaaaaaaaaaaaaaaaaaaa", 124, 64);

    // 4. Width wraps across multiple lines and fonts
    check_case(
        "width_wrap_secondary",
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ",
        128,
        64);
    check_case(
        "width_wrap_primary",
        "\e#WWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWW",
        128,
        64);
    check_case(
        "width_wrap_keyboard", "\e*0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF", 128, 64);

    // 5. All individual control symbols
    check_case("ctrl_center", "\ecCentered line", 128, 64);
    check_case("ctrl_right", "\erRight line", 128, 64);
    check_case("ctrl_primary", "\e#Primary line", 128, 64);
    check_case("ctrl_keyboard", "\e*Keyboard line", 128, 64);

    // 6. Multi-code prefixes and consecutive control codes
    check_case("multi_code_bold_center", "\e#\ecBold Centered", 128, 64);
    check_case("multi_code_mono_right", "\e*\erMono Right", 128, 64);
    check_case("multi_code_override", "\ec\e#\er\e*Override All", 128, 64);
    check_case(
        "multi_code_multiline",
        "\e#\ecTitle\n\e*\er0xDEADBEEF\nPlain body text\n\e#Bold again",
        128,
        64);

    // 7. Unknown escape sequences
    check_case("unknown_escape_x", "\exAfter unknown", 128, 64);
    check_case("unknown_escape_digit", "\e1After digit", 128, 64);
    check_case("unknown_escape_newline", "\e\nAfter esc newline", 128, 64);
    check_case("escape_mid_line", "Hello\ecNotAControlCode", 128, 64);

    // 8. Trailing lone '\e' edge cases (must advance by 1 byte and not read past NUL)
    check_case("trailing_lone_esc", "\e", 128, 64);
    check_case("trailing_esc_after_newline", "First line\n\e", 128, 64);
    check_case("trailing_esc_after_ctrl", "\e#\e", 128, 64);
    check_case("double_esc_only", "\e\e", 128, 64);
    check_case("triple_esc_only", "\e\e\e", 128, 64);

    // 9. Trailing newlines and empty lines
    check_case("trailing_newline", "Hello\n", 128, 64);
    check_case("only_newlines", "\n\n\n\n", 128, 64);
    check_case("ctrl_only_lines", "\ec\n\er\n\e#\n\e*", 128, 64);

    // 10. 4 KB dump regression check + benchmark
    char* dump_4kb = build_4kb_dump();
    check_case("dump_4kb", dump_4kb, 128, 64);
    run_benchmark(dump_4kb);
    free(dump_4kb);

    printf("text_scroll host tests: PASS\n");
    return 0;
}
