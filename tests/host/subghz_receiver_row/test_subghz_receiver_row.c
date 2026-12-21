#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <furi.h>
#include <gui/canvas_i.h>
#include <gui/elements.h>
#include <momentum/asset_packs_i.h>
#include <momentum/settings.h>

#include <applications/main/subghz/helpers/subghz_receiver_row.h>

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

static void init_test_canvas(Canvas* canvas) {
    memset(canvas, 0, sizeof(*canvas));
    canvas->fb.u8x8.next_cb = u8x8_ascii_next;
    canvas->width = 128;
    canvas->height = 64;
    canvas_set_font(canvas, FontSecondary);
}

static bool str_ends_with(const char* str, const char* suffix) {
    size_t str_len = strlen(str);
    size_t suffix_len = strlen(suffix);
    if(suffix_len > str_len) return false;
    return strcmp(str + (str_len - suffix_len), suffix) == 0;
}

static void test_format_item(void) {
    FuriString* out = furi_string_alloc();

    subghz_receiver_row_format_item(out, "KingGates Stylo4k", 0x1A2B3C4DULL);
    assert(strcmp(furi_string_get_cstr(out), "Stylo4k 1A2B3C4D") == 0);

    subghz_receiver_row_format_item(out, "Security+ 2.0", 0x123456789ABCDEF0ULL);
    assert(strcmp(furi_string_get_cstr(out), "Sec+2 123456789ABCDEF0") == 0);

    subghz_receiver_row_format_item(out, "Princeton", 0x0000000000ABCDEFULL);
    assert(strcmp(furi_string_get_cstr(out), "Princeton ABCDEF") == 0);

    /* data == 0 keeps full protocol name intact */
    subghz_receiver_row_format_item(out, "Allstar Firefly", 0);
    assert(strcmp(furi_string_get_cstr(out), "Allstar Firefly") == 0);

    subghz_receiver_row_format_item(out, "Security+ 2.0", 0);
    assert(strcmp(furi_string_get_cstr(out), "Security+ 2.0") == 0);

    furi_string_free(out);
    printf("PASS test_format_item\n");
}

static void test_fit_rows_104_and_111(Canvas* canvas) {
    FuriString* formatted = furi_string_alloc();
    FuriString* fitted = furi_string_alloc();
    const size_t widths[] = {104, 111};

    for(size_t w = 0; w < COUNT_OF(widths); w++) {
        size_t max_w = widths[w];

        /* 1. Long protocol name + 32-bit key preserves full key */
        subghz_receiver_row_fit(canvas, fitted, "VeryLongProtocolName 1A2B3C4D", 0, max_w);
        size_t px = canvas_string_width(canvas, furi_string_get_cstr(fitted));
        printf("w=%zu [32-bit long]: '%s' (%zu px)\n", max_w, furi_string_get_cstr(fitted), px);
        assert(px <= max_w);
        assert(str_ends_with(furi_string_get_cstr(fitted), "1A2B3C4D"));

        /* 2. Compact long protocol + 64-bit key, no repeats */
        subghz_receiver_row_format_item(formatted, "KingGates Stylo4k", 0x123456789ABCDEF0ULL);
        subghz_receiver_row_fit(canvas, fitted, furi_string_get_cstr(formatted), 0, max_w);
        px = canvas_string_width(canvas, furi_string_get_cstr(fitted));
        printf("w=%zu [64-bit compact]: '%s' (%zu px)\n", max_w, furi_string_get_cstr(fitted), px);
        assert(px <= max_w);
        assert(str_ends_with(furi_string_get_cstr(fitted), "9ABCDEF0"));

        /* 3. Compact long protocol + 64-bit key + repeat counter x12 */
        subghz_receiver_row_fit(canvas, fitted, furi_string_get_cstr(formatted), 11, max_w);
        px = canvas_string_width(canvas, furi_string_get_cstr(fitted));
        printf(
            "w=%zu [64-bit compact x12]: '%s' (%zu px)\n", max_w, furi_string_get_cstr(fitted), px);
        fflush(stdout);
        assert(px <= max_w);
        assert(strncmp(furi_string_get_cstr(fitted), "x12: ", 5) == 0);
        assert(str_ends_with(furi_string_get_cstr(fitted), "9ABCDEF0"));

        /* 4. Unshortened long protocol + 64-bit key + repeat counter x4 */
        subghz_receiver_row_fit(
            canvas, fitted, "CustomVeryLongProtocolName 123456789ABCDEF0", 3, max_w);
        px = canvas_string_width(canvas, furi_string_get_cstr(fitted));
        printf(
            "w=%zu [64-bit unshortened x4]: '%s' (%zu px)\n",
            max_w,
            furi_string_get_cstr(fitted),
            px);
        assert(px <= max_w);
        assert(strncmp(furi_string_get_cstr(fitted), "x4: ", 4) == 0);
        assert(str_ends_with(furi_string_get_cstr(fitted), "9ABCDEF0"));

        /* 5. KeeLoq with long manufacture name + 64-bit key + repeat counter */
        subghz_receiver_row_fit(canvas, fitted, "KL Nice_Smilo_Long 0123456789ABCDEF", 9, max_w);
        px = canvas_string_width(canvas, furi_string_get_cstr(fitted));
        printf(
            "w=%zu [KeeLoq long x10]: '%s' (%zu px)\n", max_w, furi_string_get_cstr(fitted), px);
        assert(px <= max_w);
        assert(strncmp(furi_string_get_cstr(fitted), "x10: ", 5) == 0);
        assert(str_ends_with(furi_string_get_cstr(fitted), "89ABCDEF"));

        /* 6. Hormann BiSecur get_string_brief with repeats */
        subghz_receiver_row_fit(canvas, fitted, "HBS 1C84A55B:A1B2", 2, max_w);
        px = canvas_string_width(canvas, furi_string_get_cstr(fitted));
        printf("w=%zu [HBS brief x3]: '%s' (%zu px)\n", max_w, furi_string_get_cstr(fitted), px);
        assert(px <= max_w);
        assert(strncmp(furi_string_get_cstr(fitted), "x3: ", 4) == 0);
        assert(str_ends_with(furi_string_get_cstr(fitted), "A1B2"));

        /* 7. Hormann BiSecur bad checksum (non-hex suffix -> right-side fit) */
        subghz_receiver_row_fit(canvas, fitted, "HBS Bad checksum", 99, max_w);
        px = canvas_string_width(canvas, furi_string_get_cstr(fitted));
        printf("w=%zu [HBS bad x100]: '%s' (%zu px)\n", max_w, furi_string_get_cstr(fitted), px);
        assert(px <= max_w);

        /* 8. No-key signal (data == 0) fits cleanly with standard right-side fitting */
        subghz_receiver_row_fit(canvas, fitted, "Allstar Firefly", 0, max_w);
        px = canvas_string_width(canvas, furi_string_get_cstr(fitted));
        assert(px <= max_w);
        assert(strcmp(furi_string_get_cstr(fitted), "Allstar Firefly") == 0);

        subghz_receiver_row_fit(
            canvas, fitted, "ExtremelyLongProtocolNameWithoutAnyKeyField", 0, max_w);
        px = canvas_string_width(canvas, furi_string_get_cstr(fitted));
        assert(px <= max_w);
        assert(str_ends_with(furi_string_get_cstr(fitted), "..."));

        /* 9. Short row fits unchanged */
        subghz_receiver_row_fit(canvas, fitted, "CAME 1234", 0, max_w);
        assert(strcmp(furi_string_get_cstr(fitted), "CAME 1234") == 0);
    }

    /* 10. Degenerate / edge inputs never crash or overflow */
    subghz_receiver_row_fit(canvas, fitted, "", 0, 104);
    assert(strcmp(furi_string_get_cstr(fitted), "") == 0);
    subghz_receiver_row_fit(canvas, fitted, " 12345678", 0, 104);
    assert(canvas_string_width(canvas, furi_string_get_cstr(fitted)) <= 104);
    subghz_receiver_row_fit(canvas, fitted, "Proto ", 0, 104);
    assert(canvas_string_width(canvas, furi_string_get_cstr(fitted)) <= 104);
    subghz_receiver_row_fit(canvas, fitted, "Proto 123456789ABCDEF0", 9999, 30);
    assert(canvas_string_width(canvas, furi_string_get_cstr(fitted)) <= 30);

    furi_string_free(fitted);
    furi_string_free(formatted);
    printf("PASS test_fit_rows_104_and_111\n");
}

int main(void) {
    Canvas canvas;
    init_test_canvas(&canvas);

    test_format_item();
    test_fit_rows_104_and_111(&canvas);

    printf("ALL subghz_receiver_row tests passed!\n");
    return 0;
}
