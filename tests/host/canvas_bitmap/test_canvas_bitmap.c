#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <u8g2.h>

/* Link-time wrapper for u8g2_DrawHVLine (-Wl,--wrap=u8g2_DrawHVLine) so we can
 * assert zero per-pixel calls on the ST756x R0 fast path and count calls on
 * fallback paths. */
extern void __real_u8g2_DrawHVLine(
    u8g2_t* u8g2,
    u8g2_uint_t x,
    u8g2_uint_t y,
    u8g2_uint_t len,
    uint8_t dir);

static uint64_t g_hvline_calls = 0;

void __wrap_u8g2_DrawHVLine(
    u8g2_t* u8g2,
    u8g2_uint_t x,
    u8g2_uint_t y,
    u8g2_uint_t len,
    uint8_t dir) {
    g_hvline_calls++;
    __real_u8g2_DrawHVLine(u8g2, x, y, len, dir);
}

/* Include the real firmware canvas.c so we test both canvas_draw_u8g2_bitmap
 * and the static reference blitter canvas_draw_u8g2_bitmap_int directly. */
#include "applications/services/gui/canvas.c"

/* Stubs for firmware symbols referenced by other functions in canvas.c. */
MomentumSettings momentum_settings = {.dark_mode = false};
AssetPacks* asset_packs = NULL;

const uint8_t u8g2_font_helvB08_tr[1] = {0};
const uint8_t u8g2_font_haxrcorp4089_tr[1] = {0};
const uint8_t u8g2_font_profont11_mr[1] = {0};
const uint8_t u8g2_font_profont22_tn[1] = {0};
const uint8_t u8g2_font_5x7_tr[1] = {0};

uint16_t icon_get_width(const Icon* instance) {
    (void)instance;
    return 0;
}
uint16_t icon_get_height(const Icon* instance) {
    (void)instance;
    return 0;
}
const uint8_t* icon_get_frame_data(const Icon* instance, uint32_t frame) {
    (void)instance;
    (void)frame;
    return NULL;
}
uint8_t icon_animation_get_width(const IconAnimation* instance) {
    (void)instance;
    return 0;
}
uint8_t icon_animation_get_height(const IconAnimation* instance) {
    (void)instance;
    return 0;
}
const uint8_t* icon_animation_get_data(const IconAnimation* instance) {
    (void)instance;
    return NULL;
}

uint8_t u8x8_hw_spi_stm32(u8x8_t* u8x8, uint8_t msg, uint8_t arg_int, void* arg_ptr) {
    (void)u8x8;
    (void)msg;
    (void)arg_int;
    (void)arg_ptr;
    return 1;
}
uint8_t u8g2_gpio_and_delay_stm32(u8x8_t* u8x8, uint8_t msg, uint8_t arg_int, void* arg_ptr) {
    (void)u8x8;
    (void)msg;
    (void)arg_int;
    (void)arg_ptr;
    return 1;
}
void u8g2_FillBuffer(u8g2_t* u8g2) {
    memset(u8g2->tile_buf_ptr, 0xFF, 1024);
}
void u8g2_ClearBuffer(u8g2_t* u8g2) {
    memset(u8g2->tile_buf_ptr, 0x00, 1024);
}
void u8g2_SendBuffer(u8g2_t* u8g2) {
    (void)u8g2;
}
void u8g2_SetBitmapMode(u8g2_t* u8g2, uint8_t is_transparent) {
    u8g2->bitmap_transparency = is_transparent;
}
void u8g2_SetFontMode(u8g2_t* u8g2, uint8_t is_transparent) {
    (void)u8g2;
    (void)is_transparent;
}
void u8g2_SetFontDirection(u8g2_t* u8g2, uint8_t dir) {
    (void)u8g2;
    (void)dir;
}
void u8g2_SetFont(u8g2_t* u8g2, const uint8_t* font) {
    u8g2->font = font;
}
u8g2_uint_t u8g2_DrawUTF8(u8g2_t* u8g2, u8g2_uint_t x, u8g2_uint_t y, const char* str) {
    (void)u8g2;
    (void)x;
    (void)y;
    (void)str;
    return 0;
}
u8g2_uint_t u8g2_GetUTF8Width(u8g2_t* u8g2, const char* s) {
    (void)u8g2;
    (void)s;
    return 0;
}
int8_t u8g2_GetGlyphWidth(u8g2_t* u8g2, uint16_t requested_encoding) {
    (void)u8g2;
    (void)requested_encoding;
    return 0;
}
void u8x8_utf8_init(u8x8_t* u8x8) {
    (void)u8x8;
}
uint16_t u8x8_utf8_next(u8x8_t* u8x8, uint8_t b) {
    (void)u8x8;
    return b ? b : 0x0ffff;
}
u8g2_uint_t u8g2_DrawGlyph(u8g2_t* u8g2, u8g2_uint_t x, u8g2_uint_t y, uint16_t encoding) {
    (void)u8g2;
    (void)x;
    (void)y;
    (void)encoding;
    return 0;
}
void u8g2_DrawBox(u8g2_t* u8g2, u8g2_uint_t x, u8g2_uint_t y, u8g2_uint_t w, u8g2_uint_t h) {
    (void)u8g2;
    (void)x;
    (void)y;
    (void)w;
    (void)h;
}
void u8g2_DrawRBox(
    u8g2_t* u8g2,
    u8g2_uint_t x,
    u8g2_uint_t y,
    u8g2_uint_t w,
    u8g2_uint_t h,
    u8g2_uint_t r) {
    (void)u8g2;
    (void)x;
    (void)y;
    (void)w;
    (void)h;
    (void)r;
}
void u8g2_DrawFrame(u8g2_t* u8g2, u8g2_uint_t x, u8g2_uint_t y, u8g2_uint_t w, u8g2_uint_t h) {
    (void)u8g2;
    (void)x;
    (void)y;
    (void)w;
    (void)h;
}
void u8g2_DrawRFrame(
    u8g2_t* u8g2,
    u8g2_uint_t x,
    u8g2_uint_t y,
    u8g2_uint_t w,
    u8g2_uint_t h,
    u8g2_uint_t r) {
    (void)u8g2;
    (void)x;
    (void)y;
    (void)w;
    (void)h;
    (void)r;
}
void u8g2_DrawLine(u8g2_t* u8g2, u8g2_uint_t x1, u8g2_uint_t y1, u8g2_uint_t x2, u8g2_uint_t y2) {
    (void)u8g2;
    (void)x1;
    (void)y1;
    (void)x2;
    (void)y2;
}
void u8g2_DrawCircle(u8g2_t* u8g2, u8g2_uint_t x0, u8g2_uint_t y0, u8g2_uint_t rad, uint8_t opt) {
    (void)u8g2;
    (void)x0;
    (void)y0;
    (void)rad;
    (void)opt;
}
void u8g2_DrawDisc(u8g2_t* u8g2, u8g2_uint_t x0, u8g2_uint_t y0, u8g2_uint_t rad, uint8_t opt) {
    (void)u8g2;
    (void)x0;
    (void)y0;
    (void)rad;
    (void)opt;
}
void u8g2_SetFontPosBaseline(u8g2_t* u8g2) {
    (void)u8g2;
}

/* Match Flipper's ST756x 128x64 display geometry from lib/u8g2/u8g2_glue.c. */
static const u8x8_display_info_t test_st756x_display_info = {
    .tile_width = 16,
    .tile_height = 8,
    .pixel_width = 128,
    .pixel_height = 64,
};

static uint8_t test_display_cb(u8x8_t* u8x8, uint8_t msg, uint8_t arg_int, void* arg_ptr) {
    (void)arg_int;
    (void)arg_ptr;
    if(msg == U8X8_MSG_DISPLAY_SETUP_MEMORY) {
        u8x8->display_info = &test_st756x_display_info;
    }
    return 1;
}

static uint8_t test_cad_cb(u8x8_t* u8x8, uint8_t msg, uint8_t arg_int, void* arg_ptr) {
    (void)u8x8;
    (void)msg;
    (void)arg_int;
    (void)arg_ptr;
    return 1;
}

void u8g2_Setup_st756x_flipper(
    u8g2_t* u8g2,
    const u8g2_cb_t* rotation,
    u8x8_msg_cb byte_cb,
    u8x8_msg_cb gpio_and_delay_cb) {
    static uint8_t default_buf[1024];
    u8g2_SetupDisplay(u8g2, test_display_cb, test_cad_cb, byte_cb, gpio_and_delay_cb);
    u8g2_SetupBuffer(u8g2, default_buf, 8, u8g2_ll_hvline_vertical_top_lsb, rotation);
}

static void setup_st756x_u8g2(u8g2_t* u8g2, uint8_t* fb, const u8g2_cb_t* rotation) {
    memset(u8g2, 0, sizeof(*u8g2));
    u8g2_SetupDisplay(
        u8g2, test_display_cb, test_cad_cb, u8x8_hw_spi_stm32, u8g2_gpio_and_delay_stm32);
    u8g2_SetupBuffer(u8g2, fb, 8, u8g2_ll_hvline_vertical_top_lsb, rotation);
}

static void fill_pattern(uint8_t* buf, size_t len, uint32_t seed) {
    uint32_t s = seed;
    for(size_t i = 0; i < len; i++) {
        s = s * 1664525u + 1013904223u;
        buf[i] = (uint8_t)(s >> 24);
    }
}

static uint64_t g_checks = 0;

static void check_case(
    const char* label,
    const u8g2_cb_t* cb,
    IconRotation rot,
    uint8_t draw_color,
    uint8_t transparent,
    int32_t x,
    int32_t y,
    size_t w,
    size_t h,
    const uint8_t* bitmap,
    bool use_clip_win,
    u8g2_uint_t cx0,
    u8g2_uint_t cy0,
    u8g2_uint_t cx1,
    u8g2_uint_t cy1,
    uint32_t bg_seed,
    bool expect_zero_hvline) {
    uint8_t fb_fast[1024];
    uint8_t fb_ref[1024];
    u8g2_t u_fast;
    u8g2_t u_ref;

    fill_pattern(fb_fast, sizeof(fb_fast), bg_seed);
    memcpy(fb_ref, fb_fast, sizeof(fb_ref));

    setup_st756x_u8g2(&u_fast, fb_fast, cb);
    setup_st756x_u8g2(&u_ref, fb_ref, cb);

    if(use_clip_win) {
        u8g2_SetClipWindow(&u_fast, cx0, cy0, cx1, cy1);
        u8g2_SetClipWindow(&u_ref, cx0, cy0, cx1, cy1);
    }

    u_fast.draw_color = draw_color;
    u_fast.bitmap_transparency = transparent;
    u_ref.draw_color = draw_color;
    u_ref.bitmap_transparency = transparent;

    /* Run fast path / canvas_draw_u8g2_bitmap */
    g_hvline_calls = 0;
    canvas_draw_u8g2_bitmap(&u_fast, x, y, w, h, bitmap, rot);
    uint64_t fast_hvline_calls = g_hvline_calls;

    /* Run reference per-pixel blitter matching canvas_draw_u8g2_bitmap dispatch */
    bool should_draw = true;
#ifdef U8G2_WITH_INTERSECTION
    if(u8g2_IsIntersection(&u_ref, x, y, x + w, y + h) == 0) {
        should_draw = false;
    }
#endif
    if(should_draw) {
        switch(rot) {
        case IconRotation0:
            canvas_draw_u8g2_bitmap_int(&u_ref, x, y, w, h, 0, 0, bitmap);
            break;
        case IconRotation90:
            canvas_draw_u8g2_bitmap_int(&u_ref, x, y, w, h, 0, 1, bitmap);
            break;
        case IconRotation180:
            canvas_draw_u8g2_bitmap_int(&u_ref, x, y, w, h, 1, 0, bitmap);
            break;
        case IconRotation270:
            canvas_draw_u8g2_bitmap_int(&u_ref, x, y, w, h, 1, 1, bitmap);
            break;
        default:
            break;
        }
    }

    if(u_fast.draw_color != draw_color) {
        fprintf(
            stderr,
            "FAIL [%s]: draw_color mutated: expected %u, got %u\n",
            label,
            draw_color,
            u_fast.draw_color);
        exit(1);
    }

    if(expect_zero_hvline && fast_hvline_calls != 0) {
        fprintf(
            stderr,
            "FAIL [%s]: expected 0 u8g2_DrawHVLine calls on fast path, got %llu\n",
            label,
            (unsigned long long)fast_hvline_calls);
        exit(1);
    }

    if(memcmp(fb_fast, fb_ref, sizeof(fb_fast)) != 0) {
        for(size_t i = 0; i < sizeof(fb_fast); i++) {
            if(fb_fast[i] != fb_ref[i]) {
                fprintf(
                    stderr,
                    "FAIL [%s]: fb mismatch at byte %zu (page %zu, col %zu): "
                    "fast=0x%02x ref=0x%02x (color=%u transp=%u x=%d y=%d w=%zu h=%zu)\n",
                    label,
                    i,
                    i / 128,
                    i % 128,
                    fb_fast[i],
                    fb_ref[i],
                    draw_color,
                    transparent,
                    x,
                    y,
                    w,
                    h);
                exit(1);
            }
        }
    }

    g_checks++;
}

static void custom_ll_hvline_wrapper(
    u8g2_t* u8g2,
    u8g2_uint_t x,
    u8g2_uint_t y,
    u8g2_uint_t len,
    uint8_t dir) {
    u8g2_ll_hvline_vertical_top_lsb(u8g2, x, y, len, dir);
}

static void test_matrix(void) {
    uint8_t bitmap[2048];
    fill_pattern(bitmap, sizeof(bitmap), 0xDEADBEEFu);

    /* 1. All 6 combinations of draw_color (0, 1, 2) and transparency (0, 1)
     * across aligned, unaligned, negative, clipped, and zero-size geometries. */
    struct {
        const char* name;
        int32_t x;
        int32_t y;
        size_t w;
        size_t h;
    } cases[] = {
        {"full_128x64", 0, 0, 128, 64},
        {"status_bar_128x11", 0, 0, 128, 11},
        {"aligned_16x16", 16, 16, 16, 16},
        {"unaligned_xy", 3, 5, 29, 19},
        {"single_pixel", 7, 7, 1, 1},
        {"single_row_unaligned", 5, 13, 23, 1},
        {"single_col_unaligned", 11, 3, 1, 27},
        {"within_single_page", 10, 2, 15, 4},
        {"cross_page_boundary", 1, 6, 13, 5},
        {"non_byte_width", 0, 0, 13, 9},
        {"neg_x_partial", -5, 10, 20, 16},
        {"neg_y_partial", 10, -7, 20, 20},
        {"neg_xy_partial", -11, -13, 30, 30},
        {"right_edge_clip", 115, 4, 25, 17},
        {"bottom_edge_clip", 12, 55, 21, 19},
        {"all_four_edges_clip", -8, -6, 144, 76},
        {"offscreen_left", -30, 10, 20, 10},
        {"offscreen_right", 128, 10, 20, 10},
        {"offscreen_top", 10, -20, 10, 20},
        {"offscreen_bottom", 10, 64, 10, 10},
        {"zero_width", 10, 10, 0, 16},
        {"zero_height", 10, 10, 16, 0},
        {"zero_both", 10, 10, 0, 0},
    };

    for(size_t ci = 0; ci < sizeof(cases) / sizeof(cases[0]); ci++) {
        for(uint8_t color = 0; color <= 2; color++) {
            for(uint8_t transp = 0; transp <= 1; transp++) {
                check_case(
                    cases[ci].name,
                    U8G2_R0,
                    IconRotation0,
                    color,
                    transp,
                    cases[ci].x,
                    cases[ci].y,
                    cases[ci].w,
                    cases[ci].h,
                    bitmap,
                    false,
                    0,
                    0,
                    0,
                    0,
                    (uint32_t)(ci * 17 + color * 5 + transp + 1),
                    true);
            }
        }
    }

    /* 2. Clip window tests (partial intersection, tight window, non-intersecting). */
    for(uint8_t color = 0; color <= 2; color++) {
        for(uint8_t transp = 0; transp <= 1; transp++) {
            check_case(
                "clip_win_partial",
                U8G2_R0,
                IconRotation0,
                color,
                transp,
                10,
                5,
                60,
                40,
                bitmap,
                true,
                17,
                11,
                53,
                37,
                100u + color * 3 + transp,
                true);

            check_case(
                "clip_win_single_page",
                U8G2_R0,
                IconRotation0,
                color,
                transp,
                0,
                0,
                128,
                64,
                bitmap,
                true,
                5,
                10,
                41,
                14,
                200u + color * 3 + transp,
                true);

            /* Non-intersecting clip window: is_page_clip_window_intersection == 0 */
            check_case(
                "clip_win_empty_intersection",
                U8G2_R0,
                IconRotation0,
                color,
                transp,
                0,
                0,
                128,
                64,
                bitmap,
                true,
                200,
                100,
                220,
                120,
                300u + color * 3 + transp,
                true);
        }
    }

    /* 3. Non-zero pixel_curr_row (paged buffer simulation). */
    {
        uint8_t fb_fast[1024];
        uint8_t fb_ref[1024];
        u8g2_t u_fast;
        u8g2_t u_ref;
        fill_pattern(fb_fast, sizeof(fb_fast), 0x12345678u);
        memcpy(fb_ref, fb_fast, sizeof(fb_ref));

        setup_st756x_u8g2(&u_fast, fb_fast, U8G2_R0);
        setup_st756x_u8g2(&u_ref, fb_ref, U8G2_R0);

        /* Simulate a 2-page window starting at row 16 (tile_curr_row = 2). */
        u_fast.tile_buf_height = 2;
        u_fast.tile_curr_row = 2;
        u_fast.cb->update_dimension(&u_fast);
        u_fast.cb->update_page_win(&u_fast);

        u_ref.tile_buf_height = 2;
        u_ref.tile_curr_row = 2;
        u_ref.cb->update_dimension(&u_ref);
        u_ref.cb->update_page_win(&u_ref);

        g_hvline_calls = 0;
        canvas_draw_u8g2_bitmap(&u_fast, 5, 10, 40, 30, bitmap, IconRotation0);
        assert(g_hvline_calls == 0);
        canvas_draw_u8g2_bitmap_int(&u_ref, 5, 10, 40, 30, 0, 0, bitmap);
        assert(memcmp(fb_fast, fb_ref, sizeof(fb_fast)) == 0);
        g_checks++;
    }

    /* 4. Fallback parity: IconRotation90, IconRotation180, IconRotation270. */
    IconRotation rots[] = {IconRotation90, IconRotation180, IconRotation270};
    for(size_t ri = 0; ri < 3; ri++) {
        for(uint8_t color = 0; color <= 2; color++) {
            for(uint8_t transp = 0; transp <= 1; transp++) {
                check_case(
                    "rotated_icon_fallback",
                    U8G2_R0,
                    rots[ri],
                    color,
                    transp,
                    20,
                    12,
                    19,
                    13,
                    bitmap,
                    false,
                    0,
                    0,
                    0,
                    0,
                    400u + (uint32_t)ri * 11 + color * 3 + transp,
                    false);
            }
        }
    }

    /* 5. Fallback parity: U8G2_R1, U8G2_R2 (CanvasOrientationHorizontalFlip), U8G2_R3. */
    const u8g2_cb_t* cbs[] = {U8G2_R1, U8G2_R2, U8G2_R3};
    for(size_t ci = 0; ci < 3; ci++) {
        for(uint8_t color = 0; color <= 2; color++) {
            for(uint8_t transp = 0; transp <= 1; transp++) {
                check_case(
                    "display_rotation_fallback",
                    cbs[ci],
                    IconRotation0,
                    color,
                    transp,
                    5,
                    7,
                    24,
                    17,
                    bitmap,
                    false,
                    0,
                    0,
                    0,
                    0,
                    500u + (uint32_t)ci * 11 + color * 3 + transp,
                    false);
            }
        }
    }

    /* 6. Fallback parity: custom ll_hvline != u8g2_ll_hvline_vertical_top_lsb. */
    {
        uint8_t fb_fast[1024];
        uint8_t fb_ref[1024];
        u8g2_t u_fast;
        u8g2_t u_ref;
        fill_pattern(fb_fast, sizeof(fb_fast), 0xCAFEBABEu);
        memcpy(fb_ref, fb_fast, sizeof(fb_ref));

        setup_st756x_u8g2(&u_fast, fb_fast, U8G2_R0);
        setup_st756x_u8g2(&u_ref, fb_ref, U8G2_R0);
        u_fast.ll_hvline = custom_ll_hvline_wrapper;
        u_ref.ll_hvline = custom_ll_hvline_wrapper;

        g_hvline_calls = 0;
        canvas_draw_u8g2_bitmap(&u_fast, 3, 5, 17, 13, bitmap, IconRotation0);
        assert(g_hvline_calls > 0);
        canvas_draw_u8g2_bitmap_int(&u_ref, 3, 5, 17, 13, 0, 0, bitmap);
        assert(memcmp(fb_fast, fb_ref, sizeof(fb_fast)) == 0);
        g_checks++;
    }

    /* 7. Regression check: 128x64 full-frame opaque blit makes 0 u8g2_DrawHVLine calls
     * on fast path vs 8,192 calls on canvas_draw_u8g2_bitmap_int. */
    {
        uint8_t fb[1024];
        u8g2_t u;
        setup_st756x_u8g2(&u, fb, U8G2_R0);
        u.draw_color = 1;
        u.bitmap_transparency = 0;

        g_hvline_calls = 0;
        canvas_draw_u8g2_bitmap(&u, 0, 0, 128, 64, bitmap, IconRotation0);
        assert(g_hvline_calls == 0);

        g_hvline_calls = 0;
        canvas_draw_u8g2_bitmap_int(&u, 0, 0, 128, 64, 0, 0, bitmap);
        assert(g_hvline_calls == 8192);
        g_checks++;
    }

    /* 8. Canvas-level dark mode, offset_x/offset_y, and orientation integration. */
    {
        uint8_t fb_fast[1024];
        uint8_t fb_ref[1024];
        Canvas canvas;
        memset(&canvas, 0, sizeof(canvas));
        setup_st756x_u8g2(&canvas.fb, fb_fast, U8G2_R0);
        canvas.orientation = CanvasOrientationHorizontal;
        canvas.width = 128;
        canvas.height = 64;

        u8g2_t u_ref;
        setup_st756x_u8g2(&u_ref, fb_ref, U8G2_R0);

        momentum_settings.dark_mode = true;
        canvas_clear(&canvas);
        memset(fb_ref, 0xFF, sizeof(fb_ref));

        canvas_set_color(&canvas, ColorBlack); /* inverted to ColorWhite (0) in dark mode */
        canvas_set_bitmap_mode(&canvas, false);
        canvas_frame_set(&canvas, 7, 11, 128, 64);

        g_hvline_calls = 0;
        canvas_draw_xbm(&canvas, -3, -4, 33, 21, bitmap);
        assert(g_hvline_calls == 0);

        u_ref.draw_color = ColorWhite;
        u_ref.bitmap_transparency = 0;
        canvas_draw_u8g2_bitmap_int(&u_ref, 4, 7, 33, 21, 0, 0, bitmap);
        assert(memcmp(fb_fast, fb_ref, sizeof(fb_fast)) == 0);

        /* Switch to CanvasOrientationHorizontalFlip (U8G2_R2) -> must fall back cleanly. */
        canvas_set_orientation(&canvas, CanvasOrientationHorizontalFlip);
        assert(canvas.fb.cb == U8G2_R2);
        u8g2_SetDisplayRotation(&u_ref, U8G2_R2);

        g_hvline_calls = 0;
        canvas_draw_xbm(&canvas, 2, 3, 20, 15, bitmap);
        assert(g_hvline_calls > 0);
        canvas_draw_u8g2_bitmap_int(&u_ref, 9, 14, 20, 15, 0, 0, bitmap);
        assert(memcmp(fb_fast, fb_ref, sizeof(fb_fast)) == 0);

        momentum_settings.dark_mode = false;
        g_checks++;
    }
}

static double now_us(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1e6 + (double)ts.tv_nsec * 1e-3;
}

static void run_benchmark(void) {
    uint8_t bitmap[1024];
    uint8_t fb[1024];
    u8g2_t u;
    fill_pattern(bitmap, sizeof(bitmap), 0xA5A55A5Au);
    setup_st756x_u8g2(&u, fb, U8G2_R0);

    const int iters = 20000;
    struct {
        const char* name;
        size_t w;
        size_t h;
        uint8_t transp;
    } benches[] = {
        {"128x64 full frame (opaque)", 128, 64, 0},
        {"128x64 full frame (transparent)", 128, 64, 1},
        {"128x11 status bar (opaque)", 128, 11, 0},
        {"128x11 status bar (transparent)", 128, 11, 1},
    };

    for(size_t i = 0; i < sizeof(benches) / sizeof(benches[0]); i++) {
        u.draw_color = 1;
        u.bitmap_transparency = benches[i].transp;

        double t0 = now_us();
        for(int k = 0; k < iters; k++) {
            canvas_draw_u8g2_bitmap_int(&u, 0, 0, benches[i].w, benches[i].h, 0, 0, bitmap);
        }
        double base_us = (now_us() - t0) / iters;

        double t1 = now_us();
        for(int k = 0; k < iters; k++) {
            canvas_draw_u8g2_bitmap(&u, 0, 0, benches[i].w, benches[i].h, bitmap, IconRotation0);
        }
        double fast_us = (now_us() - t1) / iters;

        printf(
            "BENCH %-32s: baseline=%.3f us/blit, fast=%.3f us/blit, speedup=%.2fx\n",
            benches[i].name,
            base_us,
            fast_us,
            base_us / fast_us);
    }
}

int main(int argc, char** argv) {
    test_matrix();
    printf("canvas_bitmap: %llu parity/regression checks passed\n", (unsigned long long)g_checks);

    if(argc > 1 && strcmp(argv[1], "--bench") == 0) {
        run_benchmark();
    }
    return 0;
}
