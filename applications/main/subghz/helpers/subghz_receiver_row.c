#include "subghz_receiver_row.h"

#include <gui/elements.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#define SUBGHZ_RECEIVER_ROW_MIN_TAIL_HEX_CHARS 8u

typedef struct {
    const char* full;
    const char* compact;
} SubGhzProtocolShortName;

static const SubGhzProtocolShortName subghz_protocol_short_names[] = {
    {"KingGates Stylo4k", "Stylo4k"}, {"Allstar Firefly", "Firefly"},
    {"Ambient_Weather", "AmbWth"},    {"Intertechno_V3", "IT_V3"},
    {"Acurite 592TXR", "Acu592"},     {"Acurite-609TXC", "Acu609"},
    {"Auriol HG06061", "AurHG06"},    {"Security+ 1.0", "Sec+1"},
    {"Security+ 2.0", "Sec+2"},       {"Alutech AT-4N", "AT-4N"},
    {"Honeywell Sec", "HwellSec"},    {"Acurite-606TX", "Acu606"},
    {"ThermoPRO-TX4", "TProTX4"},     {"Vauno-EN8822C", "Vauno"},
    {"Holtek_HT12X", "HT12X"},        {"LinearDelta3", "LinDelta3"},
    {"Dickert_MAHS", "Dickert"},      {"Somfy Keytis", "Keytis"},
    {"Somfy Telis", "Telis"},         {"Solight TE44", "SolTE44"},
    {"Wendox W6726", "Wendox"},       {"inFactory-TH", "inFact"},
    {"Schrader GG4", "SchrGG4"},      {"Beninca ARC", "Beninca"},
    {"Hormann HSM", "HSM"},           {"Nice FloR-S", "FloR-S"},
    {"Power Smart", "PwrSmart"},      {"Nero Sketch", "NeroSk"},
    {"iDo 117/111", "iDo"},           {"Treadmill37", "Tread37"},
    {"Bresser-3CH", "Bres3CH"},       {"LaCrosse_TX", "LaCros"},
    {"Auriol AHFL", "AurAHFL"},       {"Acurite-986", "Acu986"},
    {"Acurite 5n1", "Acu5n1"},        {"CAME Atomo", "Atomo"},
    {"Ditec GOL4", "GOL4"},           {"Phoenix_V2", "Phx_V2"},
    {"Revers_RB2", "Rev_RB2"},        {"Doorbell32", "DBell32"},
    {"Marantec24", "Mar24"},          {"Mastercode", "MstrCode"},
    {"Nero Radio", "NeroRad"},        {"KeyFinder2", "KeyFnd2"},
    {"TX141THBv2", "TX141v2"},        {"EMOS E601x", "EMOS601"},
};

const char* subghz_receiver_row_short_protocol_name(const char* protocol_name) {
    if(!protocol_name) {
        return "";
    }
    for(size_t i = 0; i < COUNT_OF(subghz_protocol_short_names); i++) {
        if(strcmp(protocol_name, subghz_protocol_short_names[i].full) == 0) {
            return subghz_protocol_short_names[i].compact;
        }
    }
    return protocol_name;
}

void subghz_receiver_row_format_item(FuriString* out, const char* protocol_name, uint64_t key_data) {
    furi_check(out);
    const char* name = protocol_name ? protocol_name : "";

    if(key_data != 0) {
        const char* label = subghz_receiver_row_short_protocol_name(name);
        if(!(uint32_t)(key_data >> 32)) {
            furi_string_printf(out, "%s %" PRIX32, label, (uint32_t)(key_data & 0xFFFFFFFF));
        } else {
            furi_string_printf(
                out,
                "%s %" PRIX32 "%08" PRIX32,
                label,
                (uint32_t)(key_data >> 32),
                (uint32_t)(key_data & 0xFFFFFFFF));
        }
    } else {
        furi_string_set_str(out, name);
    }
}

static bool subghz_receiver_row_is_hex_upper(char c) {
    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'F');
}

static bool subghz_receiver_row_is_signal_id(const char* token) {
    if(!token || token[0] == '\0') {
        return false;
    }

    bool has_hex = false;
    bool prev_colon = false;
    for(size_t i = 0; token[i] != '\0'; i++) {
        char c = token[i];
        if(subghz_receiver_row_is_hex_upper(c)) {
            has_hex = true;
            prev_colon = false;
        } else if(c == ':') {
            if(i == 0 || prev_colon || token[i + 1] == '\0') {
                return false;
            }
            prev_colon = true;
        } else {
            return false;
        }
    }
    return has_hex;
}

static void subghz_receiver_row_fit_prefix_strict(
    Canvas* canvas,
    FuriString* prefix,
    size_t budget,
    size_t ellipsis_width) {
    if(canvas_string_width(canvas, furi_string_get_cstr(prefix)) <= budget) {
        return;
    }

    if(budget >= ellipsis_width) {
        elements_string_fit_width(canvas, prefix, budget);
        while(furi_string_size(prefix) > 3 &&
              canvas_string_width(canvas, furi_string_get_cstr(prefix)) > budget) {
            furi_string_left(prefix, furi_string_size(prefix) - 4);
            furi_string_cat(prefix, "...");
        }
    } else {
        while(!furi_string_empty(prefix) &&
              canvas_string_width(canvas, furi_string_get_cstr(prefix)) > budget) {
            furi_string_left(prefix, furi_string_size(prefix) - 1);
        }
    }
}

static void subghz_receiver_row_fit_suffix_tail(
    Canvas* canvas,
    FuriString* out_suffix,
    const char* suffix,
    size_t suffix_len,
    size_t budget) {
    if(canvas_string_width(canvas, suffix) <= budget) {
        furi_string_set_str(out_suffix, suffix);
        return;
    }

    const char* lead = "..";
    size_t lead_width = canvas_string_width(canvas, lead);

    if(budget <= lead_width) {
        // Extreme narrow fallback: keep as many trailing chars as fit without lead-in.
        size_t start = suffix_len;
        while(start > 0) {
            if(canvas_string_width(canvas, suffix + start - 1) > budget) {
                break;
            }
            start--;
        }
        furi_string_set_str(out_suffix, suffix + start);
        return;
    }

    // Walk backwards from the end of suffix to keep maximum trailing hex digits.
    size_t start = suffix_len;
    size_t acc_width = lead_width;
    while(start > 0) {
        size_t glyph_w = canvas_glyph_width(canvas, (uint16_t)(unsigned char)suffix[start - 1]);
        if(acc_width + glyph_w > budget) {
            break;
        }
        acc_width += glyph_w;
        start--;
    }

    furi_string_printf(out_suffix, "%s%s", lead, suffix + start);
    while(start < suffix_len &&
          canvas_string_width(canvas, furi_string_get_cstr(out_suffix)) > budget) {
        start++;
        furi_string_printf(out_suffix, "%s%s", lead, suffix + start);
    }
}

void subghz_receiver_row_fit(
    Canvas* canvas,
    FuriString* out,
    const char* item_str,
    uint16_t repeats,
    size_t max_width) {
    furi_check(canvas);
    furi_check(out);

    const char* text = item_str ? item_str : "";
    char repeat_buf[16] = {0};
    if(repeats > 0) {
        snprintf(repeat_buf, sizeof(repeat_buf), "x%u: ", (unsigned)(repeats + 1));
    }

    furi_string_printf(out, "%s%s", repeat_buf, text);
    if(canvas_string_width(canvas, furi_string_get_cstr(out)) <= max_width) {
        return;
    }

    const size_t ellipsis_width = canvas_string_width(canvas, "...");

    const char* last_space = strrchr(text, ' ');
    if(!last_space || last_space == text || !subghz_receiver_row_is_signal_id(last_space + 1)) {
        subghz_receiver_row_fit_prefix_strict(canvas, out, max_width, ellipsis_width);
        return;
    }

    const char* suffix = last_space + 1;
    const size_t suffix_len = strlen(suffix);
    const size_t prefix_len = (size_t)(last_space - text);

    const size_t repeat_width = repeats > 0 ? canvas_string_width(canvas, repeat_buf) : 0;
    const size_t space_width = canvas_string_width(canvas, " ");
    const size_t suffix_width = canvas_string_width(canvas, suffix);

    if(repeat_width + space_width >= max_width) {
        subghz_receiver_row_fit_prefix_strict(canvas, out, max_width, ellipsis_width);
        return;
    }

    const size_t avail = max_width - repeat_width - space_width;

    FuriString* prefix_buf = furi_string_alloc_set_str(text);
    furi_string_left(prefix_buf, prefix_len);
    const size_t prefix_width = canvas_string_width(canvas, furi_string_get_cstr(prefix_buf));
    const size_t min_prefix_width =
        MIN(prefix_width,
            ellipsis_width + canvas_glyph_width(canvas, (uint16_t)(unsigned char)text[0]));

    if(suffix_width + min_prefix_width <= avail) {
        // Full signal ID fits while leaving room for the protocol prefix.
        size_t prefix_budget = avail - suffix_width;
        subghz_receiver_row_fit_prefix_strict(canvas, prefix_buf, prefix_budget, ellipsis_width);
        furi_string_printf(out, "%s%s %s", repeat_buf, furi_string_get_cstr(prefix_buf), suffix);

        // Guard against 1px u8g2 end-bearing rounding.
        while(canvas_string_width(canvas, furi_string_get_cstr(out)) > max_width &&
              prefix_budget > 0) {
            prefix_budget--;
            furi_string_set_str(prefix_buf, text);
            furi_string_left(prefix_buf, prefix_len);
            subghz_receiver_row_fit_prefix_strict(
                canvas, prefix_buf, prefix_budget, ellipsis_width);
            furi_string_printf(
                out, "%s%s %s", repeat_buf, furi_string_get_cstr(prefix_buf), suffix);
        }
    } else {
        // Signal ID is wide (e.g. 64-bit key + repeat counter + scrollbar):
        // cap the protocol prefix and preserve the trailing signal ID digits.
        const size_t min_tail_chars =
            MIN(suffix_len, (size_t)SUBGHZ_RECEIVER_ROW_MIN_TAIL_HEX_CHARS);
        FuriString* min_tail_probe =
            furi_string_alloc_printf("..%s", suffix + (suffix_len - min_tail_chars));
        const size_t min_tail_width =
            canvas_string_width(canvas, furi_string_get_cstr(min_tail_probe));
        furi_string_free(min_tail_probe);

        size_t prefix_cap = 0;
        if(avail > min_tail_width) {
            prefix_cap = avail - min_tail_width;
            if(prefix_cap < min_prefix_width) {
                prefix_cap = MIN(min_prefix_width, avail / 2);
            }
        } else {
            prefix_cap = MIN(min_prefix_width, avail / 3);
        }

        subghz_receiver_row_fit_prefix_strict(canvas, prefix_buf, prefix_cap, ellipsis_width);

        FuriString* head_buf =
            furi_string_alloc_printf("%s%s ", repeat_buf, furi_string_get_cstr(prefix_buf));
        size_t head_width = canvas_string_width(canvas, furi_string_get_cstr(head_buf));
        while(head_width + min_tail_width > max_width && prefix_cap > min_prefix_width) {
            prefix_cap--;
            furi_string_set_str(prefix_buf, text);
            furi_string_left(prefix_buf, prefix_len);
            subghz_receiver_row_fit_prefix_strict(canvas, prefix_buf, prefix_cap, ellipsis_width);
            furi_string_printf(head_buf, "%s%s ", repeat_buf, furi_string_get_cstr(prefix_buf));
            head_width = canvas_string_width(canvas, furi_string_get_cstr(head_buf));
        }

        size_t suffix_budget = (head_width < max_width) ? (max_width - head_width) : 0;

        FuriString* suffix_buf = furi_string_alloc();
        subghz_receiver_row_fit_suffix_tail(canvas, suffix_buf, suffix, suffix_len, suffix_budget);
        furi_string_printf(
            out, "%s%s", furi_string_get_cstr(head_buf), furi_string_get_cstr(suffix_buf));

        // Guard against 1px u8g2 end-bearing rounding.
        while(canvas_string_width(canvas, furi_string_get_cstr(out)) > max_width &&
              suffix_budget > 0) {
            suffix_budget--;
            subghz_receiver_row_fit_suffix_tail(
                canvas, suffix_buf, suffix, suffix_len, suffix_budget);
            furi_string_printf(
                out, "%s%s", furi_string_get_cstr(head_buf), furi_string_get_cstr(suffix_buf));
        }
        furi_string_free(head_buf);
        furi_string_free(suffix_buf);
    }

    furi_string_free(prefix_buf);
}
