#pragma once

#include <furi.h>
#include <gui/canvas.h>
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Return a compact display label for long Sub-GHz protocol names.
 *
 * Unknown or already-short protocol names are returned unchanged.
 */
const char* subghz_receiver_row_short_protocol_name(const char* protocol_name);

/** Format a Sub-GHz history list row from a protocol name and optional hex key.
 *
 * When key_data is non-zero, uses a compact protocol label followed by the
 * 32-bit or 64-bit uppercase hex key. When key_data is zero, preserves the
 * full protocol name unchanged.
 */
void subghz_receiver_row_format_item(FuriString* out, const char* protocol_name, uint64_t key_data);

/** Fit a Sub-GHz receiver list row within max_width pixels.
 *
 * Prepends "xN: " when repeats > 0. When item_str ends with a space-delimited
 * hex signal ID (such as a 32-bit/64-bit key or colon-separated hex brief ID),
 * fits the protocol prefix into the remaining pixel budget so the trailing
 * distinguishing signal ID stays visible instead of being clipped from the
 * right. Rows without a trailing signal ID fall back to standard right-side
 * fitting.
 */
void subghz_receiver_row_fit(
    Canvas* canvas,
    FuriString* out,
    const char* item_str,
    uint16_t repeats,
    size_t max_width);

#ifdef __cplusplus
}
#endif
