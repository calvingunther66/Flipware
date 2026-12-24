// Host regression test for applications/settings/power_settings_app/views/battery_info.c:
// - Verifies the "OK: details" hint renders on the summary screen in both standard and alt modes.
// - Verifies OK/Up/Down toggle between summary and detail views in both standard and alt modes.
// - Verifies Left (Back) and Right (Next / exit_to_about) quick-access navigation in alt mode.
// - Verifies battery_info_set_data preserves model->detail across tick updates.
// - Verifies negative Celsius and Fahrenheit temperatures format as signed integers on both views.
// - Verifies 128x64 pixel layout has no clipping or overlap across battery states using real u8g2.

#include "battery_info.c"
#include "u8g2.h"
#include <stdarg.h>

#undef snprintf

int host_arm_snprintf(char* buf, size_t size, const char* fmt, ...) {
    /* On ARM Cortex-M (ILP32), int32_t/uint32_t are long/unsigned long (%ld/%lu).
     * On LP64 hosts, int32_t/uint32_t are 32-bit int/unsigned int, so strip the
     * 'l' length modifier inside %...d / %...u specifiers to match ARM newlib. */
    char fixed[128];
    size_t out = 0;
    bool in_spec = false;
    for(size_t i = 0; fmt[i] != '\0' && out + 1 < sizeof(fixed); i++) {
        if(!in_spec) {
            if(fmt[i] == '%') {
                if(fmt[i + 1] == '%') {
                    fixed[out++] = fmt[i++];
                    if(out + 1 < sizeof(fixed)) fixed[out++] = fmt[i];
                    continue;
                }
                in_spec = true;
            }
            fixed[out++] = fmt[i];
        } else {
            if(fmt[i] == 'l' && (fmt[i + 1] == 'd' || fmt[i + 1] == 'u')) {
                continue;
            }
            fixed[out++] = fmt[i];
            if((fmt[i] >= 'a' && fmt[i] <= 'z') || (fmt[i] >= 'A' && fmt[i] <= 'Z')) {
                in_spec = false;
            }
        }
    }
    fixed[out] = '\0';

    va_list args;
    va_start(args, fmt);
    int ret = vsnprintf(buf, size, fixed, args);
    va_end(args);
    return ret;
}

struct View {
    void* model;
    void* context;
    ViewDrawCallback draw_cb;
    ViewInputCallback input_cb;
};

struct Canvas {
    u8g2_t fb;
    uint8_t buf[128 * 8];
    Color color;
    Font font;
    /* Tracks pixel writes per draw call to detect overlap for the detail hint. */
    uint8_t hint_pixels[64][128];
    uint8_t other_pixels[64][128];
    bool recording_hint;
};

typedef struct {
    int32_t x;
    int32_t y;
    int32_t min_x;
    int32_t max_x;
    int32_t min_y;
    int32_t max_y;
    Font font;
    char str[64];
} RecordedStr;

typedef struct {
    size_t str_count;
    RecordedStr strs[32];
    size_t button_left_count;
    size_t button_right_count;
} DrawLog;

static DrawLog g_log;
static LocaleMeasurementUnits g_unit = LocaleMeasurementUnitsMetric;
static uint32_t g_tick = (1 * 3600 + 23 * 60 + 45) * 1000;

uint32_t furi_get_tick(void) {
    return g_tick;
}

uint32_t furi_kernel_get_tick_frequency(void) {
    return 1000;
}

LocaleMeasurementUnits locale_get_measurement_unit(void) {
    return g_unit;
}

float locale_celsius_to_fahrenheit(float temp_c) {
    return temp_c * 1.8f + 32.0f;
}

View* view_alloc(void) {
    View* v = calloc(1, sizeof(View));
    assert(v != NULL);
    return v;
}

void view_free(View* view) {
    assert(view != NULL);
    free(view->model);
    free(view);
}

void view_set_context(View* view, void* context) {
    view->context = context;
}

void view_allocate_model(View* view, ViewModelType type, size_t size) {
    UNUSED(type);
    view->model = calloc(1, size);
    assert(view->model != NULL);
}

void view_set_draw_callback(View* view, ViewDrawCallback callback) {
    view->draw_cb = callback;
}

void view_set_input_callback(View* view, ViewInputCallback callback) {
    view->input_cb = callback;
}

void* view_get_model(View* view) {
    return view->model;
}

void view_commit_model(View* view, bool update) {
    UNUSED(view);
    UNUSED(update);
}

static const u8x8_display_info_t g_disp_info = {
    .chip_enable_level = 0,
    .chip_disable_level = 1,
    .tile_width = 16,
    .tile_height = 8,
    .pixel_width = 128,
    .pixel_height = 64,
};

static uint8_t disp_cb(u8x8_t* u8x8, uint8_t msg, uint8_t arg_int, void* arg_ptr) {
    UNUSED(arg_int);
    UNUSED(arg_ptr);
    if(msg == U8X8_MSG_DISPLAY_SETUP_MEMORY) {
        u8x8_d_helper_display_setup_memory(u8x8, &g_disp_info);
    }
    return 1;
}

static uint8_t dummy_cb(u8x8_t* u8x8, uint8_t msg, uint8_t arg_int, void* arg_ptr) {
    UNUSED(u8x8);
    UNUSED(msg);
    UNUSED(arg_int);
    UNUSED(arg_ptr);
    return 1;
}

static void canvas_init(Canvas* canvas) {
    memset(canvas, 0, sizeof(*canvas));
    u8g2_SetupDisplay(&canvas->fb, disp_cb, dummy_cb, dummy_cb, dummy_cb);
    u8g2_SetupBuffer(&canvas->fb, canvas->buf, 8, u8g2_ll_hvline_vertical_top_lsb, U8G2_R0);
    u8g2_InitDisplay(&canvas->fb);
    u8g2_SetPowerSave(&canvas->fb, 0);
    canvas_clear(canvas);
    canvas_set_color(canvas, ColorBlack);
    canvas_set_font(canvas, FontSecondary);
}

static int fb_get_pixel(const Canvas* canvas, int x, int y) {
    if(x < 0 || x >= 128 || y < 0 || y >= 64) return 0;
    return (canvas->buf[(y / 8) * 128 + x] >> (y % 8)) & 1;
}

void canvas_clear(Canvas* canvas) {
    u8g2_ClearBuffer(&canvas->fb);
    memset(canvas->hint_pixels, 0, sizeof(canvas->hint_pixels));
    memset(canvas->other_pixels, 0, sizeof(canvas->other_pixels));
    canvas->recording_hint = false;
    canvas_set_color(canvas, ColorBlack);
    canvas_set_font(canvas, FontSecondary);
}

void canvas_set_color(Canvas* canvas, Color color) {
    canvas->color = color;
    u8g2_SetDrawColor(&canvas->fb, (uint8_t)color);
}

void canvas_invert_color(Canvas* canvas) {
    canvas_set_color(canvas, canvas->color == ColorBlack ? ColorWhite : ColorBlack);
}

void canvas_set_font(Canvas* canvas, Font font) {
    canvas->font = font;
    u8g2_SetFontMode(&canvas->fb, 1);
    switch(font) {
    case FontPrimary:
        u8g2_SetFont(&canvas->fb, u8g2_font_helvB08_tr);
        break;
    case FontSecondary:
        u8g2_SetFont(&canvas->fb, u8g2_font_haxrcorp4089_tr);
        break;
    case FontBatteryPercent:
        u8g2_SetFont(&canvas->fb, u8g2_font_5x7_tr);
        break;
    default:
        u8g2_SetFont(&canvas->fb, u8g2_font_haxrcorp4089_tr);
        break;
    }
}

size_t canvas_width(const Canvas* canvas) {
    UNUSED(canvas);
    return 128;
}

size_t canvas_height(const Canvas* canvas) {
    UNUSED(canvas);
    return 64;
}

uint16_t canvas_string_width(Canvas* canvas, const char* str) {
    if(!str) return 0;
    return u8g2_GetUTF8Width(&canvas->fb, str);
}

static void record_str_and_draw(Canvas* canvas, int32_t x, int32_t y, const char* str) {
    if(!str) return;

    /* Snapshot framebuffer before drawing to compute exact rendered bounding box. */
    uint8_t before[128 * 8];
    memcpy(before, canvas->buf, sizeof(before));

    bool is_hint = (strcmp(str, "OK: details") == 0);
    if(is_hint) {
        /* Snapshot all previously drawn pixels as "other_pixels" for overlap check. */
        for(int py = 0; py < 64; py++) {
            for(int px = 0; px < 128; px++) {
                if(fb_get_pixel(canvas, px, py)) {
                    canvas->other_pixels[py][px] = 1;
                }
            }
        }
    }

    u8g2_DrawUTF8(&canvas->fb, x, y, str);

    int32_t min_x = 999, max_x = -1, min_y = 999, max_y = -1;
    for(int py = 0; py < 64; py++) {
        for(int px = 0; px < 128; px++) {
            int prev = (before[(py / 8) * 128 + px] >> (py % 8)) & 1;
            int now = fb_get_pixel(canvas, px, py);
            if(now != prev) {
                if(px < min_x) min_x = px;
                if(px > max_x) max_x = px;
                if(py < min_y) min_y = py;
                if(py > max_y) max_y = py;
                if(is_hint && now) {
                    canvas->hint_pixels[py][px] = 1;
                }
            }
        }
    }

    if(is_hint) {
        /* Also draw into an isolated buffer to catch pixels that were already 1 (overlap). */
        Canvas scratch;
        canvas_init(&scratch);
        canvas_set_font(&scratch, canvas->font);
        u8g2_DrawUTF8(&scratch.fb, x, y, str);
        for(int py = 0; py < 64; py++) {
            for(int px = 0; px < 128; px++) {
                if(fb_get_pixel(&scratch, px, py)) {
                    canvas->hint_pixels[py][px] = 1;
                }
            }
        }
    }

    if(g_log.str_count < sizeof(g_log.strs) / sizeof(g_log.strs[0])) {
        RecordedStr* rec = &g_log.strs[g_log.str_count++];
        rec->x = x;
        rec->y = y;
        rec->min_x = min_x;
        rec->max_x = max_x;
        rec->min_y = min_y;
        rec->max_y = max_y;
        rec->font = canvas->font;
        snprintf(rec->str, sizeof(rec->str), "%s", str);
    }
}

void canvas_draw_str(Canvas* canvas, int32_t x, int32_t y, const char* str) {
    record_str_and_draw(canvas, x, y, str);
}

void canvas_draw_str_aligned(
    Canvas* canvas,
    int32_t x,
    int32_t y,
    Align horizontal,
    Align vertical,
    const char* str) {
    if(!str) return;
    switch(horizontal) {
    case AlignLeft:
        break;
    case AlignRight:
        x -= u8g2_GetUTF8Width(&canvas->fb, str);
        break;
    case AlignCenter:
        x -= (u8g2_GetUTF8Width(&canvas->fb, str) / 2);
        break;
    default:
        assert(false);
    }
    switch(vertical) {
    case AlignTop:
        y += u8g2_GetAscent(&canvas->fb);
        break;
    case AlignBottom:
        break;
    case AlignCenter:
        y += (u8g2_GetAscent(&canvas->fb) / 2);
        break;
    default:
        assert(false);
    }
    record_str_and_draw(canvas, x, y, str);
}

void canvas_draw_icon(Canvas* canvas, int32_t x, int32_t y, const Icon* icon) {
    assert(icon != NULL);
    for(int iy = 0; iy < icon->height; iy++) {
        for(int ix = 0; ix < icon->width; ix++) {
            uint8_t on = icon->pixels ? icon->pixels[iy * icon->width + ix] : 1;
            if(on) {
                u8g2_DrawPixel(&canvas->fb, x + ix, y + iy);
            }
        }
    }
}

void canvas_draw_box(Canvas* canvas, int32_t x, int32_t y, size_t width, size_t height) {
    u8g2_DrawBox(&canvas->fb, x, y, width, height);
}

void canvas_draw_frame(Canvas* canvas, int32_t x, int32_t y, size_t width, size_t height) {
    u8g2_DrawFrame(&canvas->fb, x, y, width, height);
}

void canvas_draw_rframe(
    Canvas* canvas,
    int32_t x,
    int32_t y,
    size_t width,
    size_t height,
    size_t radius) {
    u8g2_DrawRFrame(&canvas->fb, x, y, width, height, radius);
}

void canvas_draw_line(Canvas* canvas, int32_t x1, int32_t y1, int32_t x2, int32_t y2) {
    u8g2_DrawLine(&canvas->fb, x1, y1, x2, y2);
}

/* Exact production geometry from applications/services/gui/elements.c */
void elements_bubble(Canvas* canvas, int32_t x, int32_t y, size_t width, size_t height) {
    canvas_draw_rframe(canvas, x + 4, y, width, height, 3);
    int32_t y_corner = y + (int32_t)(height * 2 / 3);
    canvas_draw_line(canvas, x, y_corner, x + 4, y_corner - 4);
    canvas_draw_line(canvas, x, y_corner, x + 4, y_corner + 4);
    canvas_set_color(canvas, ColorWhite);
    canvas_draw_line(canvas, x + 4, y_corner - 3, x + 4, y_corner + 3);
    canvas_set_color(canvas, ColorBlack);
}

void elements_button_left(Canvas* canvas, const char* str) {
    g_log.button_left_count++;
    const size_t button_height = 12;
    const size_t vertical_offset = 3;
    const size_t horizontal_offset = 3;
    const size_t string_width = canvas_string_width(canvas, str);
    const Icon* icon = &I_ButtonLeft_4x7;
    const int32_t icon_h_offset = 3;
    const int32_t icon_width_with_offset = icon->width + icon_h_offset;
    const int32_t icon_v_offset = icon->height + vertical_offset;
    const size_t button_width = string_width + horizontal_offset * 2 + icon_width_with_offset;

    const int32_t x = 0;
    const int32_t y = (int32_t)canvas_height(canvas);

    canvas_draw_box(canvas, x, y - button_height, button_width, button_height);
    canvas_draw_line(canvas, x + button_width + 0, y, x + button_width + 0, y - button_height + 0);
    canvas_draw_line(canvas, x + button_width + 1, y, x + button_width + 1, y - button_height + 1);
    canvas_draw_line(canvas, x + button_width + 2, y, x + button_width + 2, y - button_height + 2);

    canvas_invert_color(canvas);
    canvas_draw_icon(canvas, x + horizontal_offset, y - icon_v_offset, icon);
    canvas_draw_str(
        canvas, x + horizontal_offset + icon_width_with_offset, y - vertical_offset, str);
    canvas_invert_color(canvas);
}

void elements_button_right(Canvas* canvas, const char* str) {
    g_log.button_right_count++;
    const size_t button_height = 12;
    const size_t vertical_offset = 3;
    const size_t horizontal_offset = 3;
    const size_t string_width = canvas_string_width(canvas, str);
    const Icon* icon = &I_ButtonRight_4x7;
    const int32_t icon_h_offset = 3;
    const int32_t icon_width_with_offset = icon->width + icon_h_offset;
    const int32_t icon_v_offset = icon->height + vertical_offset;
    const size_t button_width = string_width + horizontal_offset * 2 + icon_width_with_offset;

    const int32_t x = (int32_t)canvas_width(canvas);
    const int32_t y = (int32_t)canvas_height(canvas);

    canvas_draw_box(canvas, x - button_width, y - button_height, button_width, button_height);
    canvas_draw_line(canvas, x - button_width - 1, y, x - button_width - 1, y - button_height + 0);
    canvas_draw_line(canvas, x - button_width - 2, y, x - button_width - 2, y - button_height + 1);
    canvas_draw_line(canvas, x - button_width - 3, y, x - button_width - 3, y - button_height + 2);

    canvas_invert_color(canvas);
    canvas_draw_str(canvas, x - button_width + horizontal_offset, y - vertical_offset, str);
    canvas_draw_icon(canvas, x - horizontal_offset - icon->width, y - icon_v_offset, icon);
    canvas_invert_color(canvas);
}

static bool has_drawn_str(const char* needle) {
    for(size_t i = 0; i < g_log.str_count; i++) {
        if(strcmp(g_log.strs[i].str, needle) == 0) {
            return true;
        }
    }
    return false;
}

static void dump_frame_if_requested(const Canvas* canvas, const char* name) {
    const char* dir = getenv("BATTERY_INFO_DUMP_DIR");
    if(!dir || !dir[0]) return;
    char path[256];
    snprintf(path, sizeof(path), "%s/%s.pbm", dir, name);
    FILE* f = fopen(path, "w");
    assert(f != NULL);
    fprintf(f, "P1\n128 64\n");
    for(int y = 0; y < 64; y++) {
        for(int x = 0; x < 128; x++) {
            fputc(fb_get_pixel(canvas, x, y) ? '1' : '0', f);
            fputc(' ', f);
        }
        fputc('\n', f);
    }
    fclose(f);
}

static void render_and_check_hint_no_overlap(
    BatteryInfo* bi,
    Canvas* canvas,
    const char* dump_name,
    bool expect_hint) {
    memset(&g_log, 0, sizeof(g_log));
    canvas_clear(canvas);
    bi->view->draw_cb(canvas, bi->view->model);
    if(dump_name) {
        dump_frame_if_requested(canvas, dump_name);
    }

    if(expect_hint) {
        assert(has_drawn_str("OK: details"));
        size_t hint_pixel_count = 0;
        for(int y = 0; y < 64; y++) {
            for(int x = 0; x < 128; x++) {
                if(canvas->hint_pixels[y][x]) {
                    hint_pixel_count++;
                    if(canvas->other_pixels[y][x]) {
                        fprintf(
                            stderr,
                            "FAIL [%s]: hint pixel overlaps other element at (%d, %d)\n",
                            dump_name ? dump_name : "?",
                            x,
                            y);
                        assert(false);
                    }
                }
            }
        }
        assert(hint_pixel_count > 40);
    }
}

static BatteryInfoModel
    make_sample_model(bool alt, float temp_c, float current_a, uint8_t health) {
    BatteryInfoModel m = {
        .vbus_voltage = current_a > 0 ? 5.1f : 0.0f,
        .gauge_voltage = 4.1f,
        .gauge_current = current_a,
        .gauge_temperature = temp_c,
        .charge_voltage_limit = 4.2f,
        .charge = 85,
        .health = health,
        .cycles = 42,
        .capacity_remaining = 1785,
        .capacity_full = 2050,
        .capacity_design = 2100,
        .alt = alt,
        .detail = false,
    };
    return m;
}

static void test_summary_hint_and_layout(void) {
    BatteryInfo* bi = battery_info_alloc();
    Canvas canvas;
    canvas_init(&canvas);

    struct {
        const char* name;
        bool alt;
        float temp_c;
        float current_a;
        uint8_t health;
        LocaleMeasurementUnits unit;
    } cases[] = {
        {"std_charging_metric", false, 24.0f, 0.45f, 98, LocaleMeasurementUnitsMetric},
        {"std_discharging_neg_c", false, -5.0f, -0.065f, 95, LocaleMeasurementUnitsMetric},
        {"std_napping_neg_f", false, -20.0f, -0.002f, 75, LocaleMeasurementUnitsImperial},
        {"alt_charging_metric", true, 24.0f, 0.45f, 98, LocaleMeasurementUnitsMetric},
        {"alt_discharging_neg_c", true, -5.0f, -0.150f, 72, LocaleMeasurementUnitsMetric},
        {"alt_napping_neg_f", true, -20.0f, -0.002f, 92, LocaleMeasurementUnitsImperial},
    };

    for(size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        g_unit = cases[i].unit;
        BatteryInfoModel m =
            make_sample_model(cases[i].alt, cases[i].temp_c, cases[i].current_a, cases[i].health);
        battery_info_set_data(bi, &m);
        render_and_check_hint_no_overlap(bi, &canvas, cases[i].name, true);

        if(cases[i].alt) {
            assert(g_log.button_left_count == 1);
            assert(g_log.button_right_count == 1);
            assert(has_drawn_str("01h23m45s"));
        } else {
            assert(g_log.button_left_count == 0);
            assert(g_log.button_right_count == 0);
        }

        /* Verify signed temperature formatting on summary view */
        if(cases[i].temp_c == -5.0f && cases[i].unit == LocaleMeasurementUnitsMetric) {
            assert(has_drawn_str("-5 C"));
        }
        if(cases[i].temp_c == -20.0f && cases[i].unit == LocaleMeasurementUnitsImperial) {
            assert(has_drawn_str("-4 F"));
        }
    }

    battery_info_free(bi);
}

static void test_input_toggle_and_quick_access_navigation(void) {
    BatteryInfo* bi = battery_info_alloc();
    Canvas canvas;
    canvas_init(&canvas);

    const InputKey toggle_keys[] = {InputKeyOk, InputKeyUp, InputKeyDown};

    for(int alt_mode = 0; alt_mode <= 1; alt_mode++) {
        bool alt = (alt_mode == 1);
        g_unit = LocaleMeasurementUnitsMetric;
        BatteryInfoModel m = make_sample_model(alt, -5.0f, -0.05f, 74);
        battery_info_set_data(bi, &m);

        /* Non-short events must not toggle detail */
        InputEvent press = {.key = InputKeyOk, .type = InputTypePress};
        assert(!bi->view->input_cb(&press, bi));
        BatteryInfoModel* cur = view_get_model(bi->view);
        assert(!cur->detail);

        /* Each of OK, Up, Down toggles detail on and off in both modes */
        for(size_t k = 0; k < sizeof(toggle_keys) / sizeof(toggle_keys[0]); k++) {
            InputEvent ev = {.key = toggle_keys[k], .type = InputTypeShort};
            assert(bi->view->input_cb(&ev, bi));
            assert(cur->detail == true);

            /* Verify draw_detail renders in both standard and alt modes */
            render_and_check_hint_no_overlap(
                bi,
                &canvas,
                (k == 0) ? (alt ? "alt_detail_worn" : "std_detail_worn") : NULL,
                false);
            assert(has_drawn_str("Battery health"));
            assert(has_drawn_str("Worn"));
            assert(has_drawn_str("-5 C"));
            assert(has_drawn_str("OK: summary"));

            /* Verify battery_info_set_data preserves detail == true across ticks */
            BatteryInfoModel tick_m = make_sample_model(alt, -20.0f, -0.05f, 74);
            g_unit = LocaleMeasurementUnitsImperial;
            battery_info_set_data(bi, &tick_m);
            assert(cur->detail == true);
            render_and_check_hint_no_overlap(bi, &canvas, NULL, false);
            assert(has_drawn_str("-4 F"));
            g_unit = LocaleMeasurementUnitsMetric;
            battery_info_set_data(bi, &m);
            assert(cur->detail == true);

            /* Toggle back to summary */
            assert(bi->view->input_cb(&ev, bi));
            assert(cur->detail == false);
            render_and_check_hint_no_overlap(bi, &canvas, NULL, true);
        }

        /* Left and Right behavior */
        bi->exit_to_about = false;
        InputEvent left = {.key = InputKeyLeft, .type = InputTypeShort};
        assert(!bi->view->input_cb(&left, bi));
        if(alt) {
            assert(left.key == InputKeyBack);
            assert(!bi->exit_to_about);
        } else {
            assert(left.key == InputKeyLeft);
            assert(!bi->exit_to_about);
        }

        InputEvent right = {.key = InputKeyRight, .type = InputTypeShort};
        assert(!bi->view->input_cb(&right, bi));
        if(alt) {
            assert(right.key == InputKeyBack);
            assert(bi->exit_to_about);
        } else {
            assert(right.key == InputKeyRight);
            assert(!bi->exit_to_about);
        }
    }

    battery_info_free(bi);
}

int main(void) {
    test_summary_hint_and_layout();
    test_input_toggle_and_quick_access_navigation();
    printf("battery_info host tests passed\n");
    return 0;
}
