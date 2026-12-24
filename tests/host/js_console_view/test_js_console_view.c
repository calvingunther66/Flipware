// Host regression test and benchmark for hoisted strlen and batched view-model
// updates in applications/system/js_app/views/console_view.c.

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "applications/system/js_app/views/console_view.c"

struct Canvas {
    int unused;
};

struct View {
    void* model;
    ViewModelType model_type;
    ViewDrawCallback draw_cb;
    ViewInputCallback input_cb;
    ViewUpdateCallback update_cb;
    void* update_ctx;
    int lock_depth;
};

static size_t g_lock_count = 0;
static size_t g_unlock_count = 0;
static size_t g_redraw_count = 0;

static size_t g_draw_str_count = 0;
static size_t g_draw_ellipsis_count = 0;
static char g_draw_strs[32][32];

#ifdef WRAP_STRLEN
size_t __real_strlen(const char* s);
static size_t g_strlen_calls = 0;
static bool g_count_strlen = false;

size_t __wrap_strlen(const char* s) {
    if(g_count_strlen) {
        g_strlen_calls++;
    }
    return __real_strlen(s);
}
#endif

static void reset_counters(void) {
    g_lock_count = 0;
    g_unlock_count = 0;
    g_redraw_count = 0;
}

static void reset_draw_log(void) {
    g_draw_str_count = 0;
    g_draw_ellipsis_count = 0;
    memset(g_draw_strs, 0, sizeof(g_draw_strs));
}

View* view_alloc(void) {
    View* view = calloc(1, sizeof(View));
    assert(view != NULL);
    return view;
}

void view_free(View* view) {
    assert(view != NULL);
    assert(view->lock_depth == 0);
    free(view->model);
    free(view);
}

void view_set_draw_callback(View* view, ViewDrawCallback callback) {
    assert(view != NULL);
    view->draw_cb = callback;
}

void view_set_input_callback(View* view, ViewInputCallback callback) {
    assert(view != NULL);
    view->input_cb = callback;
}

void view_set_update_callback(View* view, ViewUpdateCallback callback) {
    assert(view != NULL);
    view->update_cb = callback;
}

void view_set_update_callback_context(View* view, void* context) {
    assert(view != NULL);
    view->update_ctx = context;
}

void view_allocate_model(View* view, ViewModelType type, size_t size) {
    assert(view != NULL);
    assert(type == ViewModelTypeLocking);
    assert(size > 0);
    view->model_type = type;
    view->model = calloc(1, size);
    assert(view->model != NULL);
}

void* view_get_model(View* view) {
    assert(view != NULL);
    view->lock_depth++;
    g_lock_count++;
    return view->model;
}

void view_commit_model(View* view, bool update) {
    assert(view != NULL);
    assert(view->lock_depth > 0);
    view->lock_depth--;
    g_unlock_count++;
    if(update) {
        g_redraw_count++;
        if(view->update_cb) {
            view->update_cb(view, view->update_ctx);
        }
    }
}

void canvas_set_color(Canvas* canvas, Color color) {
    UNUSED(canvas);
    UNUSED(color);
}

void canvas_set_font(Canvas* canvas, Font font) {
    UNUSED(canvas);
    UNUSED(font);
}

void canvas_set_custom_u8g2_font(Canvas* canvas, const uint8_t* font) {
    UNUSED(canvas);
    UNUSED(font);
}

uint8_t canvas_current_font_height(const Canvas* canvas) {
    UNUSED(canvas);
    return 8;
}

void canvas_draw_str(Canvas* canvas, int32_t x, int32_t y, const char* str) {
    UNUSED(canvas);
    UNUSED(x);
    UNUSED(y);
    if(strcmp(str, "...") == 0) {
        g_draw_ellipsis_count++;
    }
    if(g_draw_str_count < COUNT_OF(g_draw_strs)) {
        snprintf(g_draw_strs[g_draw_str_count], sizeof(g_draw_strs[0]), "%s", str);
        g_draw_str_count++;
    }
}

// Reference baseline implementation (pre-optimization) for parity & benchmark.
__attribute__((noinline)) void baseline_console_view_push_line(
    JsConsoleView* console_view,
    const char* text,
    bool line_trimmed) {
    with_view_model(
        console_view->view,
        JsConsoleViewModel * model,
        {
            FuriString* str_temp = model->text[0];
            for(size_t i = 0; i < CONSOLE_LINES - 1; i++) {
                model->text[i] = model->text[i + 1];
            }
            if(!line_trimmed) {
                furi_string_printf(str_temp, "%.*s", LINE_LEN_MAX, text);
            } else {
                furi_string_printf(str_temp, "%.*s  ", LINE_LEN_MAX - 1, text);
            }
            model->text[CONSOLE_LINES - 1] = str_temp;
        },
        true);
}

__attribute__((noinline)) static void
    baseline_console_view_print(JsConsoleView* console_view, const char* text) {
    char line_buf[LINE_LEN_MAX + 1];
    uint8_t line_buf_cnt = 0;
    uint8_t utf8_bytes_left = 0;
    uint8_t line_break_cnt = 0;
    bool line_trim = false;

    for(size_t i = 0; i < strlen(text); i++) {
        if(text[i] & 0x80) {
            if(utf8_bytes_left > 0) {
                utf8_bytes_left--;
                if(utf8_bytes_left == 0) {
                    line_buf[line_buf_cnt++] = '?';
                }
            } else {
                if((text[i] & 0xE0) == 0xC0) {
                    utf8_bytes_left = 1;
                } else if((text[i] & 0xF0) == 0xE0) {
                    utf8_bytes_left = 2;
                } else if((text[i] & 0xF8) == 0xF0) {
                    utf8_bytes_left = 3;
                } else {
                    line_buf[line_buf_cnt++] = '?';
                }
            }
        } else {
            if(utf8_bytes_left > 0) {
                utf8_bytes_left = 0;
                line_buf[line_buf_cnt++] = '?';
                if(line_buf_cnt >= LINE_LEN_MAX) {
                    line_break_cnt++;
                    if(line_break_cnt >= LINE_BREAKS_MAX) {
                        line_trim = true;
                        break;
                    }
                    line_buf[line_buf_cnt] = '\0';
                    baseline_console_view_push_line(console_view, line_buf, false);
                    line_buf_cnt = 1;
                    line_buf[0] = ' ';
                }
            }

            if(text[i] == '\n') {
                line_buf[line_buf_cnt] = '\0';
                line_buf_cnt = 0;
                baseline_console_view_push_line(console_view, line_buf, false);
            } else {
                line_buf[line_buf_cnt++] = text[i];
            }

            if(line_buf_cnt >= LINE_LEN_MAX) {
                line_break_cnt++;
                if(line_break_cnt >= LINE_BREAKS_MAX) {
                    line_trim = true;
                    break;
                }
                line_buf[line_buf_cnt] = '\0';
                baseline_console_view_push_line(console_view, line_buf, false);
                line_buf_cnt = 1;
                line_buf[0] = ' ';
            }
        }
    }
    if(line_buf_cnt > 0) {
        line_buf[line_buf_cnt] = '\0';
        baseline_console_view_push_line(console_view, line_buf, line_trim);
    }
}

static void assert_models_equal(JsConsoleView* a, JsConsoleView* b) {
    JsConsoleViewModel* ma = a->view->model;
    JsConsoleViewModel* mb = b->view->model;
    for(size_t i = 0; i < CONSOLE_LINES; i++) {
        assert(strcmp(furi_string_get_cstr(ma->text[i]), furi_string_get_cstr(mb->text[i])) == 0);
        assert(furi_string_size(ma->text[i]) == furi_string_size(mb->text[i]));
    }
}

static void build_40_line_1000_byte_payload(char* buf, size_t buf_size) {
    size_t pos = 0;
    for(size_t line = 0; line < 40; line++) {
        int n = snprintf(buf + pos, buf_size - pos, "L%02zu_0123456789abcdefghij\n", line);
        assert(n == 25);
        pos += (size_t)n;
    }
    assert(pos == 1000);
}

static void test_empty_and_incomplete_utf8(void) {
    JsConsoleView* opt = console_view_alloc();
    JsConsoleView* base = console_view_alloc();

    reset_counters();
    console_view_print(opt, "");
    console_view_print(opt, "\xC3");
    console_view_print(opt, "\xE2\x82");
    console_view_print(opt, "\xF0\x9F\x98");
    assert(g_lock_count == 0);
    assert(g_unlock_count == 0);
    assert(g_redraw_count == 0);

    baseline_console_view_print(base, "");
    baseline_console_view_print(base, "\xC3");
    baseline_console_view_print(base, "\xE2\x82");
    baseline_console_view_print(base, "\xF0\x9F\x98");
    assert_models_equal(opt, base);

    console_view_free(opt);
    console_view_free(base);
}

static void test_single_line_and_consecutive_newlines(void) {
    JsConsoleView* opt = console_view_alloc();
    JsConsoleView* base = console_view_alloc();

    reset_counters();
    console_view_print(opt, "hello console");
    assert(g_lock_count == 1);
    assert(g_unlock_count == 1);
    assert(g_redraw_count == 1);
    baseline_console_view_print(base, "hello console");
    assert_models_equal(opt, base);

    reset_counters();
    console_view_print(opt, "\n\n");
    assert(g_lock_count == 1);
    assert(g_unlock_count == 1);
    assert(g_redraw_count == 1);
    baseline_console_view_print(base, "\n\n");
    assert_models_equal(opt, base);

    JsConsoleViewModel* m = opt->view->model;
    assert(strcmp(furi_string_get_cstr(m->text[5]), "hello console") == 0);
    assert(strcmp(furi_string_get_cstr(m->text[6]), "") == 0);
    assert(strcmp(furi_string_get_cstr(m->text[7]), "") == 0);

    console_view_free(opt);
    console_view_free(base);
}

static void test_multiline_over_8_lines(void) {
    char payload[1001];
    build_40_line_1000_byte_payload(payload, sizeof(payload));

    JsConsoleView* opt = console_view_alloc();
    JsConsoleView* base = console_view_alloc();

    reset_counters();
    console_view_print(opt, payload);
    assert(g_lock_count == 1);
    assert(g_unlock_count == 1);
    assert(g_redraw_count == 1);

    reset_counters();
    baseline_console_view_print(base, payload);
    assert(g_lock_count == 40);
    assert(g_redraw_count == 40);

    assert_models_equal(opt, base);

    JsConsoleViewModel* m = opt->view->model;
    for(size_t i = 0; i < CONSOLE_LINES; i++) {
        char expected[32];
        snprintf(expected, sizeof(expected), "L%02zu_0123456789abcdefghij", 32 + i);
        assert(strcmp(furi_string_get_cstr(m->text[i]), expected) == 0);
    }

    // Sequential print after overflow still shifts correctly
    reset_counters();
    console_view_print(opt, "after1\nafter2\nafter3");
    assert(g_lock_count == 1);
    assert(g_redraw_count == 1);
    baseline_console_view_print(base, "after1\nafter2\nafter3");
    assert_models_equal(opt, base);

    console_view_free(opt);
    console_view_free(base);
}

static void test_utf8_replacement_and_wrap(void) {
    const char* cases[] = {
        "a\xC3\xA9"
        "b\xE2\x82\xAC"
        "c\xF0\x9F\x98\x80"
        "d\x80"
        "e",
        // Interrupted UTF-8 right at LINE_LEN_MAX boundary
        "012345678901234567890123\xC3"
        "XYZ",
        // Interrupted UTF-8 followed by newline
        "hello\xE2\x82\nworld",
        // Multiple wraps with UTF-8 + trim
        "012345678901234567890123\xC3"
        "ABCDEFGHIJKLMNOPQRSTUVW"
        "XYZ01234567890123456789\xC3"
        "END",
    };

    for(size_t c = 0; c < COUNT_OF(cases); c++) {
        JsConsoleView* opt = console_view_alloc();
        JsConsoleView* base = console_view_alloc();

        reset_counters();
        console_view_print(opt, cases[c]);
        assert(g_lock_count == 1);
        assert(g_redraw_count == 1);

        baseline_console_view_print(base, cases[c]);
        assert_models_equal(opt, base);

        console_view_free(opt);
        console_view_free(base);
    }
}

static void test_line_breaks_max_trim_and_draw_ellipsis(void) {
    const char* long_line = "0123456789abcdefghijklmno"
                            "PQRSTUVWXYZ0123456789abc"
                            "DEFGHIJKLMNOPQRSTUVWXYZZZ";

    JsConsoleView* opt = console_view_alloc();
    JsConsoleView* base = console_view_alloc();

    reset_counters();
    console_view_print(opt, long_line);
    assert(g_lock_count == 1);
    assert(g_redraw_count == 1);

    baseline_console_view_print(base, long_line);
    assert_models_equal(opt, base);

    JsConsoleViewModel* m = opt->view->model;
    assert(strcmp(furi_string_get_cstr(m->text[5]), "0123456789abcdefghijklmno") == 0);
    assert(strcmp(furi_string_get_cstr(m->text[6]), " PQRSTUVWXYZ0123456789abc") == 0);
    assert(strcmp(furi_string_get_cstr(m->text[7]), " DEFGHIJKLMNOPQRSTUVWXYZ  ") == 0);
    assert(furi_string_size(m->text[7]) == LINE_LEN_MAX + 1);

    Canvas canvas = {0};
    reset_draw_log();
    opt->view->draw_cb(&canvas, m);
    assert(g_draw_ellipsis_count == 1);

    console_view_free(opt);
    console_view_free(base);
}

#ifdef WRAP_STRLEN
static uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static void run_benchmark(void) {
    char payload[1001];
    build_40_line_1000_byte_payload(payload, sizeof(payload));

    JsConsoleView* opt = console_view_alloc();
    JsConsoleView* base = console_view_alloc();

    // Verify exact per-call metrics on 40-line 1,000-byte print
    reset_counters();
    g_strlen_calls = 0;
    g_count_strlen = true;
    baseline_console_view_print(base, payload);
    g_count_strlen = false;
    size_t base_locks = g_lock_count;
    size_t base_redraws = g_redraw_count;
    size_t base_strlens = g_strlen_calls;

    reset_counters();
    g_strlen_calls = 0;
    g_count_strlen = true;
    console_view_print(opt, payload);
    g_count_strlen = false;
    size_t opt_locks = g_lock_count;
    size_t opt_redraws = g_redraw_count;
    size_t opt_strlens = g_strlen_calls;

    assert_models_equal(opt, base);
    assert(base_locks == 40);
    assert(base_redraws == 40);
    assert(base_strlens == 1001);
    assert(opt_locks == 1);
    assert(opt_redraws == 1);
    assert(opt_strlens == 1);

    // Wall-clock benchmark over 20,000 iterations
    const size_t iters = 20000;
    uint64_t t0 = now_ns();
    for(size_t i = 0; i < iters; i++) {
        baseline_console_view_print(base, payload);
    }
    uint64_t base_ns = now_ns() - t0;

    uint64_t t1 = now_ns();
    for(size_t i = 0; i < iters; i++) {
        console_view_print(opt, payload);
    }
    uint64_t opt_ns = now_ns() - t1;

    double base_us = (double)base_ns / (double)iters / 1000.0;
    double opt_us = (double)opt_ns / (double)iters / 1000.0;
    double speedup = base_us / opt_us;

    printf(
        "40-line 1000-byte print (%zu iters):\n"
        "  baseline:  locks=%zu  redraws=%zu  strlen=%zu  avg=%.3f us\n"
        "  optimized: locks=%zu  redraws=%zu  strlen=%zu  avg=%.3f us (%.2fx speedup)\n",
        iters,
        base_locks,
        base_redraws,
        base_strlens,
        base_us,
        opt_locks,
        opt_redraws,
        opt_strlens,
        opt_us,
        speedup);

    console_view_free(opt);
    console_view_free(base);
}
#endif

int main(void) {
    test_empty_and_incomplete_utf8();
    test_single_line_and_consecutive_newlines();
    test_multiline_over_8_lines();
    test_utf8_replacement_and_wrap();
    test_line_breaks_max_trim_and_draw_ellipsis();
#ifdef WRAP_STRLEN
    run_benchmark();
#endif
    printf("js_console_view tests passed\n");
    return 0;
}
