// Host unit tests, regression checks, and benchmarks for bounded line checkpoint cache
// and incremental append layout in applications/services/gui/modules/text_box.c.

#define _POSIX_C_SOURCE 200809L

#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "text_box.c"

// --- Minimal View / Canvas / Elements stubs ---

struct View {
    void* context;
    ViewDrawCallback draw_callback;
    ViewInputCallback input_callback;
    void* model;
};

struct Canvas {
    Font font;
    uint64_t glyph_width_calls;
    size_t scrollbar_pos;
    size_t scrollbar_total;
    char last_rendered[1024];
};

View* view_alloc(void) {
    return calloc(1, sizeof(View));
}

void view_free(View* view) {
    if(!view) return;
    free(view->model);
    free(view);
}

void view_set_context(View* view, void* context) {
    view->context = context;
}

void view_set_draw_callback(View* view, ViewDrawCallback callback) {
    view->draw_callback = callback;
}

void view_set_input_callback(View* view, ViewInputCallback callback) {
    view->input_callback = callback;
}

void view_allocate_model(View* view, ViewModelType type, size_t size) {
    UNUSED(type);
    view->model = calloc(1, size);
}

void* view_get_model(View* view) {
    return view->model;
}

void view_commit_model(View* view, bool update) {
    UNUSED(view);
    UNUSED(update);
}

void canvas_clear(Canvas* canvas) {
    canvas->last_rendered[0] = '\0';
}

void canvas_set_font(Canvas* canvas, Font font) {
    canvas->font = font;
}

size_t canvas_current_font_height(const Canvas* canvas) {
    switch(canvas->font) {
    case FontKeyboard:
        return 9; // 56 / 9 = 6 lines on screen
    case FontPrimary:
        return 10;
    default:
        return 8; // 56 / 8 = 7 lines on screen (FontSecondary)
    }
}

size_t canvas_glyph_width(Canvas* canvas, uint16_t symbol) {
    canvas->glyph_width_calls++;
    if(canvas->font == FontKeyboard) {
        return 6; // Fixed 6 px -> 20 chars per 120 px line
    }
    if(symbol == 'i' || symbol == 'l' || symbol == '.' || symbol == ' ') {
        return 3;
    }
    if(symbol == 'W' || symbol == 'M') {
        return 7;
    }
    return 5;
}

void elements_slightly_rounded_frame(Canvas* canvas, int32_t x, int32_t y, size_t w, size_t h) {
    UNUSED(canvas);
    UNUSED(x);
    UNUSED(y);
    UNUSED(w);
    UNUSED(h);
}

void elements_scrollbar(Canvas* canvas, size_t pos, size_t total) {
    canvas->scrollbar_pos = pos;
    canvas->scrollbar_total = total;
}

void elements_multiline_text(Canvas* canvas, int32_t x, int32_t y, const char* text) {
    UNUSED(x);
    UNUSED(y);
    snprintf(canvas->last_rendered, sizeof(canvas->last_rendered), "%s", text ? text : "");
}

// --- Test helpers ---

static int g_failures = 0;

#define EXPECT(cond, fmt, ...)                                                             \
    do {                                                                                   \
        if(!(cond)) {                                                                      \
            fprintf(stderr, "FAIL [%s:%d]: " fmt "\n", __FILE__, __LINE__, ##__VA_ARGS__); \
            g_failures++;                                                                  \
        }                                                                                  \
    } while(0)

static void draw_text_box(TextBox* tb, Canvas* canvas) {
    View* view = text_box_get_view(tb);
    view->draw_callback(canvas, view->model);
}

static TextBoxModel* get_model(TextBox* tb) {
    return (TextBoxModel*)view_get_model(text_box_get_view(tb));
}

// --- Reference baseline implementation (pre-patch text_box.c semantics) ---

typedef struct {
    TextBoxFont font;
    TextBoxFocus focus;
    const char* text;
    int32_t scroll_pos;
    int32_t scroll_num;
    int32_t lines_on_screen;
    int32_t line_offset;
    int32_t text_offset;
    FuriString* text_on_screen;
    FuriString* text_line;
} BaselineModel;

static void baseline_seek_next_line(Canvas* canvas, BaselineModel* model) {
    size_t line_width = 0;
    while(model->text[model->text_offset] != '\0') {
        char symb = model->text[model->text_offset];
        if(symb == '\n') {
            model->text_offset++;
            break;
        } else {
            size_t glyph_width = canvas_glyph_width(canvas, symb);
            if(line_width + glyph_width > TEXT_BOX_TEXT_WIDTH) {
                break;
            }
            line_width += glyph_width;
            model->text_offset++;
        }
    }
}

static void baseline_seek_prev_line(Canvas* canvas, BaselineModel* model) {
    int32_t start_text_offset = model->text_offset;

    do {
        if(model->text_offset == 0) break;
        model->text_offset--;
        if(model->text_offset == 0) break;
        if(model->text[model->text_offset] == '\n') {
            model->text_offset--;
        }
    } while(false);

    while(model->text_offset > 0) {
        if(model->text[model->text_offset] == '\n') {
            model->text_offset++;
            break;
        }
        model->text_offset--;
    }

    int32_t current_text_offset = model->text_offset;
    while(true) {
        baseline_seek_next_line(canvas, model);
        if(model->text_offset == start_text_offset) {
            break;
        }
        current_text_offset = model->text_offset;
    }
    model->text_offset = current_text_offset;
}

static void baseline_update_screen_text(Canvas* canvas, BaselineModel* model) {
    furi_string_reset(model->text_on_screen);
    furi_string_reset(model->text_line);

    int32_t start_text_offset = model->text_offset;
    for(int32_t i = 0; i < model->lines_on_screen; i++) {
        int32_t current_line_text_offset = model->text_offset;
        baseline_seek_next_line(canvas, model);
        int32_t next_line_text_offset = model->text_offset;
        furi_string_set_strn(
            model->text_line,
            &model->text[current_line_text_offset],
            next_line_text_offset - current_line_text_offset);
        size_t str_len = furi_string_size(model->text_line);
        if(str_len == 0 || furi_string_get_char(model->text_line, str_len - 1) != '\n') {
            furi_string_push_back(model->text_line, '\n');
        }
        furi_string_cat(model->text_on_screen, model->text_line);
        if(model->text[model->text_offset] == '\0') break;
    }
    model->text_offset = start_text_offset;
}

static void baseline_prepare(Canvas* canvas, BaselineModel* model) {
    canvas_set_font(canvas, model->font == TextBoxFontHex ? FontKeyboard : FontSecondary);

    int32_t lines_num = 0;
    model->text_offset = 0;
    model->scroll_num = 0;
    model->scroll_pos = 0;
    model->line_offset = 0;
    model->lines_on_screen = TEXT_BOX_TEXT_HEIGHT / canvas_current_font_height(canvas);

    int32_t window_offset[TEXT_BOX_MAX_LINES_PER_SCREEN] = {0};
    do {
        window_offset[lines_num % model->lines_on_screen] = model->text_offset;
        baseline_seek_next_line(canvas, model);
        lines_num++;
    } while(model->text[model->text_offset] != '\0');
    model->text_offset = 0;
    lines_num++;

    if(model->focus == TextBoxFocusEnd) {
        if(lines_num > model->lines_on_screen) {
            model->text_offset = window_offset[(lines_num - 1) % model->lines_on_screen];
        }
    }

    if(lines_num > model->lines_on_screen) {
        model->scroll_num = lines_num - model->lines_on_screen;
        model->scroll_pos = (model->focus == TextBoxFocusEnd) ? model->scroll_num - 1 : 0;
    }

    baseline_update_screen_text(canvas, model);
    model->line_offset = model->scroll_pos;
}

static void baseline_scroll_to(Canvas* canvas, BaselineModel* model, int32_t new_pos) {
    canvas_set_font(canvas, model->font == TextBoxFontHex ? FontKeyboard : FontSecondary);
    model->scroll_pos = new_pos;
    int32_t delta = model->scroll_pos - model->line_offset;
    if(delta >= 0) {
        for(int32_t i = 0; i < delta; i++) {
            baseline_seek_next_line(canvas, model);
        }
    } else {
        for(int32_t i = 0; i < -delta; i++) {
            baseline_seek_prev_line(canvas, model);
        }
    }
    baseline_update_screen_text(canvas, model);
    model->line_offset = model->scroll_pos;
}

static void
    check_parity_state(const char* label, const TextBoxModel* patched, const BaselineModel* base) {
    EXPECT(
        patched->scroll_num == base->scroll_num,
        "%s: scroll_num mismatch (%d vs %d)",
        label,
        patched->scroll_num,
        base->scroll_num);
    EXPECT(
        patched->scroll_pos == base->scroll_pos,
        "%s: scroll_pos mismatch (%d vs %d)",
        label,
        patched->scroll_pos,
        base->scroll_pos);
    EXPECT(
        patched->text_offset == base->text_offset,
        "%s: text_offset mismatch (%d vs %d)",
        label,
        patched->text_offset,
        base->text_offset);
    EXPECT(
        strcmp(
            furi_string_get_cstr(patched->text_on_screen),
            furi_string_get_cstr(base->text_on_screen)) == 0,
        "%s: text_on_screen mismatch\n  patched: [%s]\n  base:    [%s]",
        label,
        furi_string_get_cstr(patched->text_on_screen),
        furi_string_get_cstr(base->text_on_screen));
}

static void verify_scroll_parity(
    const char* label,
    const char* text,
    TextBoxFont font,
    TextBoxFocus focus) {
    TextBox* tb = text_box_alloc();
    Canvas c_patched = {0};
    Canvas c_base = {0};

    text_box_set_font(tb, font);
    text_box_set_focus(tb, focus);
    text_box_set_text(tb, text);
    draw_text_box(tb, &c_patched);

    BaselineModel base = {
        .font = font,
        .focus = focus,
        .text = text,
        .text_on_screen = furi_string_alloc(),
        .text_line = furi_string_alloc(),
    };
    baseline_prepare(&c_base, &base);
    check_parity_state(label, get_model(tb), &base);

    // Exercise scrolling down and up at step sizes 1, 3, and 5
    const int32_t steps[] = {1, 3, 5};
    for(size_t s = 0; s < sizeof(steps) / sizeof(steps[0]); s++) {
        int32_t step = steps[s];
        // Scroll to bottom
        while(get_model(tb)->scroll_num > 0 &&
              get_model(tb)->scroll_pos < get_model(tb)->scroll_num - 1) {
            text_box_process_down(tb, (uint8_t)step);
            draw_text_box(tb, &c_patched);
            baseline_scroll_to(&c_base, &base, get_model(tb)->scroll_pos);
            check_parity_state(label, get_model(tb), &base);
        }
        // Scroll back to top
        while(get_model(tb)->scroll_pos > 0) {
            text_box_process_up(tb, (uint8_t)step);
            draw_text_box(tb, &c_patched);
            baseline_scroll_to(&c_base, &base, get_model(tb)->scroll_pos);
            check_parity_state(label, get_model(tb), &base);
        }
    }

    furi_string_free(base.text_on_screen);
    furi_string_free(base.text_line);
    text_box_free(tb);
}

// --- Generators ---

static char* make_wrapped_paragraph(size_t target_lines, size_t chars_per_line) {
    size_t len = target_lines * chars_per_line;
    char* buf = malloc(len + 1);
    const char alphabet[] = "0123456789ABCDEFabcdefWMin. ";
    size_t alpha_len = sizeof(alphabet) - 1;
    for(size_t i = 0; i < len; i++) {
        buf[i] = alphabet[(i * 7 + i / 13) % alpha_len];
    }
    buf[len] = '\0';
    return buf;
}

static char* make_multi_paragraph(size_t paragraphs) {
    FuriString* s = furi_string_alloc();
    for(size_t p = 0; p < paragraphs; p++) {
        if(p % 3 == 0) {
            furi_string_cat_printf(s, "Short line %zu\n", p);
        } else if(p % 3 == 1) {
            furi_string_cat_printf(
                s,
                "Paragraph %zu with enough text to wrap across multiple display lines on Flipper Zero screen!\n",
                p);
        } else {
            furi_string_cat_printf(s, "\n");
        }
    }
    char* out = strdup(furi_string_get_cstr(s));
    furi_string_free(s);
    return out;
}

// --- Test 1: Baseline parity across text shapes, fonts, focus modes, and stride compaction ---

static void test_baseline_parity(void) {
    const TextBoxFont fonts[] = {TextBoxFontText, TextBoxFontHex};
    const TextBoxFocus focuses[] = {TextBoxFocusStart, TextBoxFocusEnd};

    const char* short_cases[] = {
        "",
        "A",
        "Hello, Flipper!",
        "Hello\n",
        "One\nTwo\nThree\n",
        "1\n2\n3\n4\n5\n6\n",
        "1\n2\n3\n4\n5\n6\n7\n",
        "1\n2\n3\n4\n5\n6\n7\n8\n",
        "\n\n\n\n\n\n\n\n\n",
    };

    for(size_t f = 0; f < 2; f++) {
        for(size_t fo = 0; fo < 2; fo++) {
            for(size_t c = 0; c < sizeof(short_cases) / sizeof(short_cases[0]); c++) {
                verify_scroll_parity("short", short_cases[c], fonts[f], focuses[fo]);
            }
        }
    }

    char* multi = make_multi_paragraph(25);
    verify_scroll_parity("multi_text_start", multi, TextBoxFontText, TextBoxFocusStart);
    verify_scroll_parity("multi_text_end", multi, TextBoxFontText, TextBoxFocusEnd);
    verify_scroll_parity("multi_hex_end", multi, TextBoxFontHex, TextBoxFocusEnd);
    free(multi);

    // 200-line single wrapped paragraph (no newlines)
    char* long_para = make_wrapped_paragraph(200, 20);
    verify_scroll_parity("para200_hex_end", long_para, TextBoxFontHex, TextBoxFocusEnd);
    verify_scroll_parity("para200_text_start", long_para, TextBoxFontText, TextBoxFocusStart);
    free(long_para);

    // >600-line paragraph forcing checkpoint stride compaction (64 * 8 = 512 -> stride 16)
    char* huge_para = make_wrapped_paragraph(650, 20);
    TextBox* tb = text_box_alloc();
    Canvas c_patched = {0};
    Canvas c_base = {0};
    text_box_set_font(tb, TextBoxFontHex);
    text_box_set_focus(tb, TextBoxFocusEnd);
    text_box_set_text(tb, huge_para);
    draw_text_box(tb, &c_patched);

    EXPECT(
        get_model(tb)->checkpoint_shift > TEXT_BOX_CHECKPOINT_BASE_SHIFT,
        "Expected stride compaction on 650-line text, got shift=%u",
        get_model(tb)->checkpoint_shift);
    EXPECT(
        get_model(tb)->checkpoint_count <= TEXT_BOX_CHECKPOINT_COUNT,
        "Checkpoint count exceeded fixed capacity");

    BaselineModel base = {
        .font = TextBoxFontHex,
        .focus = TextBoxFocusEnd,
        .text = huge_para,
        .text_on_screen = furi_string_alloc(),
        .text_line = furi_string_alloc(),
    };
    baseline_prepare(&c_base, &base);
    check_parity_state("huge_para_init", get_model(tb), &base);

    // Sample upward jumps across the entire 650-line range
    for(int32_t i = 0; i < 40; i++) {
        text_box_process_up(tb, 17);
        draw_text_box(tb, &c_patched);
        baseline_scroll_to(&c_base, &base, get_model(tb)->scroll_pos);
        check_parity_state("huge_para_up", get_model(tb), &base);
    }

    furi_string_free(base.text_on_screen);
    furi_string_free(base.text_line);
    text_box_free(tb);
    free(huge_para);
}

// --- Test 2: Font switches, in-place overwrites, reset, and FuriString reallocations ---

static void test_invalidation_and_append_detection(void) {
    TextBox* tb = text_box_alloc();
    Canvas c_patched = {0};
    Canvas c_base = {0};
    BaselineModel base = {
        .font = TextBoxFontHex,
        .focus = TextBoxFocusEnd,
        .text_on_screen = furi_string_alloc(),
        .text_line = furi_string_alloc(),
    };

    // Fixed buffer overwritten in place (like rpc_debug_app)
    char fixed_buf[512];
    snprintf(fixed_buf, sizeof(fixed_buf), "01 02 03 04 05 06 07 08 09 0A\n");
    text_box_set_font(tb, TextBoxFontHex);
    text_box_set_focus(tb, TextBoxFocusEnd);
    text_box_set_text(tb, fixed_buf);
    draw_text_box(tb, &c_patched);
    base.text = fixed_buf;
    baseline_prepare(&c_base, &base);
    check_parity_state("inplace_init", get_model(tb), &base);

    // 1. In-place overwrite with LONGER completely different text at SAME pointer
    snprintf(
        fixed_buf,
        sizeof(fixed_buf),
        "REPLACED_PACKET_HEADER_WITH_LONGER_PAYLOAD_THAT_WRAPS_ACROSS_MULTIPLE_LINES_0123456789ABCDEF");
    text_box_set_text(tb, fixed_buf);
    draw_text_box(tb, &c_patched);
    base.text = fixed_buf;
    baseline_prepare(&c_base, &base);
    check_parity_state("inplace_longer_overwrite", get_model(tb), &base);

    // 2. Single-byte mutation in the middle of the buffer + append at end
    fixed_buf[5] = 'X';
    strcat(fixed_buf, " APPENDED");
    text_box_set_text(tb, fixed_buf);
    draw_text_box(tb, &c_patched);
    base.text = fixed_buf;
    baseline_prepare(&c_base, &base);
    check_parity_state("inplace_middle_edit", get_model(tb), &base);

    // 3. In-place overwrite with SHORTER text
    snprintf(fixed_buf, sizeof(fixed_buf), "Short");
    text_box_set_text(tb, fixed_buf);
    draw_text_box(tb, &c_patched);
    base.text = fixed_buf;
    baseline_prepare(&c_base, &base);
    check_parity_state("inplace_shorter_overwrite", get_model(tb), &base);

    // 4. Font switch invalidates cache and re-wraps immediately on next draw
    snprintf(
        fixed_buf,
        sizeof(fixed_buf),
        "WWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWW");
    text_box_set_text(tb, fixed_buf);
    draw_text_box(tb, &c_patched);

    text_box_set_font(tb, TextBoxFontText);
    draw_text_box(tb, &c_patched);
    base.font = TextBoxFontText;
    base.text = fixed_buf;
    baseline_prepare(&c_base, &base);
    check_parity_state("font_switch_to_text", get_model(tb), &base);

    // 5. text_box_reset clears cache cleanly
    text_box_reset(tb);
    EXPECT(!get_model(tb)->cache_valid, "text_box_reset must invalidate cache");
    EXPECT(get_model(tb)->checkpoint_count == 0, "text_box_reset must clear checkpoints");

    // 6. FuriString growth across reallocations (different pointer, same prefix)
    FuriString* log = furi_string_alloc();
    text_box_set_font(tb, TextBoxFontHex);
    text_box_set_focus(tb, TextBoxFocusEnd);
    base.font = TextBoxFontHex;
    base.focus = TextBoxFocusEnd;

    const char* prev_ptr = NULL;
    bool saw_realloc = false;
    for(int i = 0; i < 60; i++) {
        furi_string_cat_printf(log, "EV%02d: AA BB CC DD EE FF 00 11\n", i);
        const char* cur_ptr = furi_string_get_cstr(log);
        if(prev_ptr && cur_ptr != prev_ptr) {
            saw_realloc = true;
        }
        prev_ptr = cur_ptr;

        c_patched.glyph_width_calls = 0;
        text_box_set_text(tb, cur_ptr);
        draw_text_box(tb, &c_patched);

        base.text = cur_ptr;
        baseline_prepare(&c_base, &base);
        check_parity_state("furi_string_append", get_model(tb), &base);

        // Once buffer is large, incremental append must NOT rescan from byte 0
        if(i >= 30) {
            EXPECT(
                c_patched.glyph_width_calls < 450,
                "FuriString append at i=%d did too many glyph calls (%" PRIu64 ")",
                i,
                c_patched.glyph_width_calls);
        }
    }
    EXPECT(saw_realloc, "Expected FuriString to reallocate during 60-chunk growth");

    // 7. Identical text re-set (no new bytes) does zero relayout scans
    c_patched.glyph_width_calls = 0;
    text_box_set_text(tb, furi_string_get_cstr(log));
    draw_text_box(tb, &c_patched);
    EXPECT(
        c_patched.glyph_width_calls < 200,
        "Unchanged text re-set scanned too many glyphs (%" PRIu64 ")",
        c_patched.glyph_width_calls);

    furi_string_free(log);
    furi_string_free(base.text_on_screen);
    furi_string_free(base.text_line);
    text_box_free(tb);
}

// --- Test 3: Upward scroll benchmark & regression check (200-line wrapped paragraph) ---

static void test_upward_scroll_benchmark(void) {
    // 200 lines of 20 chars each in FontKeyboard (6 px/char = 120 px/line), no newlines
    char* para = make_wrapped_paragraph(200, 20);

    TextBox* tb = text_box_alloc();
    Canvas c_patched = {0};
    text_box_set_font(tb, TextBoxFontHex);
    text_box_set_focus(tb, TextBoxFocusEnd);
    text_box_set_text(tb, para);
    draw_text_box(tb, &c_patched);

    Canvas c_base = {0};
    BaselineModel base = {
        .font = TextBoxFontHex,
        .focus = TextBoxFocusEnd,
        .text = para,
        .text_on_screen = furi_string_alloc(),
        .text_line = furi_string_alloc(),
    };
    baseline_prepare(&c_base, &base);
    check_parity_state("bench_up_init", get_model(tb), &base);

    uint64_t patched_total = 0;
    uint64_t patched_max_step = 0;
    uint64_t base_total = 0;
    int32_t steps = 0;

    while(get_model(tb)->scroll_pos > 0) {
        c_patched.glyph_width_calls = 0;
        text_box_process_up(tb, 1);
        draw_text_box(tb, &c_patched);
        patched_total += c_patched.glyph_width_calls;
        if(c_patched.glyph_width_calls > patched_max_step) {
            patched_max_step = c_patched.glyph_width_calls;
        }

        c_base.glyph_width_calls = 0;
        baseline_scroll_to(&c_base, &base, get_model(tb)->scroll_pos);
        base_total += c_base.glyph_width_calls;

        check_parity_state("bench_up_step", get_model(tb), &base);
        steps++;
    }

    double speedup = (patched_total > 0) ? ((double)base_total / (double)patched_total) : 0.0;
    printf(
        "[BENCH] Upward scroll (%d steps, 200-line wrapped paragraph):\n"
        "        baseline glyph_width calls: %" PRIu64 "\n"
        "        patched  glyph_width calls: %" PRIu64 " (max/step: %" PRIu64 ", %.1fx fewer)\n",
        steps,
        base_total,
        patched_total,
        patched_max_step,
        speedup);

    // Acceptance criteria: >= 10x fewer total calls and bounded per-step calls
    EXPECT(
        patched_total * 10 <= base_total,
        "Upward scroll reduction < 10x (baseline=%" PRIu64 ", patched=%" PRIu64 ")",
        base_total,
        patched_total);
    // Max per step: (stride - 1) nav lines + lines_on_screen redraw lines <= 15 lines * 21 glyphs
    EXPECT(
        patched_max_step <= 350,
        "Upward scroll max per-step glyph calls unbounded (%" PRIu64 ")",
        patched_max_step);

    furi_string_free(base.text_on_screen);
    furi_string_free(base.text_line);
    text_box_free(tb);
    free(para);
}

// --- Test 4: Incremental append benchmark & regression check (100 chunks, TextBoxFocusEnd) ---

static void test_incremental_append_benchmark(void) {
    const int chunks = 100;
    FuriString* buf = furi_string_alloc();

    TextBox* tb = text_box_alloc();
    Canvas c_patched = {0};
    text_box_set_font(tb, TextBoxFontHex);
    text_box_set_focus(tb, TextBoxFocusEnd);

    Canvas c_base = {0};
    BaselineModel base = {
        .font = TextBoxFontHex,
        .focus = TextBoxFocusEnd,
        .text_on_screen = furi_string_alloc(),
        .text_line = furi_string_alloc(),
    };

    uint64_t patched_total = 0;
    uint64_t base_total = 0;
    uint64_t patched_first10 = 0;
    uint64_t patched_last10 = 0;

    for(int i = 0; i < chunks; i++) {
        // 40 chars per chunk (2 wrapped lines of 20 chars each)
        furi_string_cat_printf(buf, "CHUNK%03d_0123456789ABCDEF_0123456789AB\n", i);
        const char* cstr = furi_string_get_cstr(buf);

        c_patched.glyph_width_calls = 0;
        text_box_set_text(tb, cstr);
        draw_text_box(tb, &c_patched);
        patched_total += c_patched.glyph_width_calls;
        if(i < 10) patched_first10 += c_patched.glyph_width_calls;
        if(i >= chunks - 10) patched_last10 += c_patched.glyph_width_calls;

        c_base.glyph_width_calls = 0;
        base.text = cstr;
        baseline_prepare(&c_base, &base);
        base_total += c_base.glyph_width_calls;

        check_parity_state("bench_append", get_model(tb), &base);
    }

    double speedup = (patched_total > 0) ? ((double)base_total / (double)patched_total) : 0.0;
    printf(
        "[BENCH] Incremental append (%d chunks, TextBoxFocusEnd, %zu bytes total):\n"
        "        baseline glyph_width calls: %" PRIu64 "\n"
        "        patched  glyph_width calls: %" PRIu64 " (%.1fx fewer)\n"
        "        patched first-10 chunks: %" PRIu64 ", last-10 chunks: %" PRIu64 "\n",
        chunks,
        furi_string_size(buf),
        base_total,
        patched_total,
        speedup,
        patched_first10,
        patched_last10);

    // Regression assertions: linear total cost, not O(M^2) rescan from byte 0
    EXPECT(
        patched_total * 5 <= base_total,
        "Append layout reduction too small (baseline=%" PRIu64 ", patched=%" PRIu64 ")",
        base_total,
        patched_total);
    EXPECT(
        patched_last10 <= patched_first10 * 3 + 1000,
        "Append layout grew super-linearly (first10=%" PRIu64 ", last10=%" PRIu64 ")",
        patched_first10,
        patched_last10);

    furi_string_free(buf);
    furi_string_free(base.text_on_screen);
    furi_string_free(base.text_line);
    text_box_free(tb);
}

// --- Test 5: Lifecycle & memory-leak check across alloc/reset/free ---

static void test_lifecycle_no_leaks(void) {
    Canvas canvas = {0};
    char* text = make_wrapped_paragraph(50, 20);
    for(int iter = 0; iter < 20; iter++) {
        TextBox* tb = text_box_alloc();
        text_box_set_font(tb, (iter % 2) ? TextBoxFontHex : TextBoxFontText);
        text_box_set_focus(tb, (iter % 2) ? TextBoxFocusEnd : TextBoxFocusStart);
        text_box_set_text(tb, text);
        draw_text_box(tb, &canvas);
        text_box_process_up(tb, 3);
        draw_text_box(tb, &canvas);
        text_box_reset(tb);
        text_box_set_text(tb, "After reset\nline 2");
        draw_text_box(tb, &canvas);
        text_box_free(tb);
    }
    free(text);
}

int main(void) {
    printf("sizeof(TextBoxModel) = %zu bytes\n", sizeof(TextBoxModel));
    test_baseline_parity();
    test_invalidation_and_append_detection();
    test_upward_scroll_benchmark();
    test_incremental_append_benchmark();
    test_lifecycle_no_leaks();

    if(g_failures > 0) {
        fprintf(stderr, "FAILED with %d errors\n", g_failures);
        return 1;
    }
    printf("ALL text_box host tests passed!\n");
    return 0;
}
