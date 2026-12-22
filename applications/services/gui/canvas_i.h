/**
 * @file canvas_i.h
 * GUI: internal Canvas API
 */

#pragma once

#include "canvas.h"
#include <u8g2.h>
#include <toolbox/compress.h>
#include <m-array.h>
#include <m-algo.h>
#include <furi.h>

#define ICON_DECOMPRESSOR_BUFFER_SIZE (128u * 64 / 8)

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*CanvasCommitCallback)(
    uint8_t* data,
    size_t size,
    CanvasOrientation orientation,
    void* context);

typedef struct {
    CanvasCommitCallback callback;
    void* context;
} CanvasCallbackPair;

ARRAY_DEF(CanvasCallbackPairArray, CanvasCallbackPair, M_POD_OPLIST); //-V658

#define M_OPL_CanvasCallbackPairArray_t() ARRAY_OPLIST(CanvasCallbackPairArray, M_POD_OPLIST)

ALGO_DEF(CanvasCallbackPairArray, CanvasCallbackPairArray_t);

/** Canvas structure
 */
struct Canvas {
    u8g2_t fb;
    CanvasOrientation orientation;
    size_t offset_x;
    size_t offset_y;
    size_t width;
    size_t height;
    CompressIcon* compress_icon;
    CanvasCallbackPairArray_t canvas_callback_pair;
    FuriMutex* mutex;
    bool scroll_overflow;
};

/** Allocate memory and initialize canvas
 *
 * @return     Canvas instance
 */
Canvas* canvas_init(void);

/** Free canvas memory
 *
 * @param      canvas  Canvas instance
 */
void canvas_free(Canvas* canvas);

/** Set drawing region relative to real screen buffer
 *
 * @param      canvas    Canvas instance
 * @param      offset_x  x coordinate offset
 * @param      offset_y  y coordinate offset
 * @param      width     width
 * @param      height    height
 */
void canvas_frame_set(
    Canvas* canvas,
    int32_t offset_x,
    int32_t offset_y,
    size_t width,
    size_t height);

/** Set canvas orientation
 *
 * @param      canvas       Canvas instance
 * @param      orientation  CanvasOrientation
 */
void canvas_set_orientation(Canvas* canvas, CanvasOrientation orientation);

/** Get canvas orientation
 *
 * @param      canvas  Canvas instance
 *
 * @return     CanvasOrientation
 */
CanvasOrientation canvas_get_orientation(const Canvas* canvas);

/** Draw a u8g2 bitmap
 *
 * @param      u8g2     u8g2 instance
 * @param      x        x coordinate
 * @param      y        y coordinate
 * @param      width    width
 * @param      height   height
 * @param      bitmap   bitmap
 * @param      rotation rotation
 */
void canvas_draw_u8g2_bitmap(
    u8g2_t* u8g2,
    int32_t x,
    int32_t y,
    size_t width,
    size_t height,
    const uint8_t* bitmap,
    IconRotation rotation);

/** Add canvas commit callback.
 *
 * This callback will be called upon Canvas commit.
 * 
 * @param      canvas    Canvas instance
 * @param      callback  CanvasCommitCallback
 * @param      context   CanvasCommitCallback context
 */
void canvas_add_framebuffer_callback(Canvas* canvas, CanvasCommitCallback callback, void* context);

/** Remove canvas commit callback.
 *
 * @param      canvas    Canvas instance
 * @param      callback  CanvasCommitCallback
 * @param      context   CanvasCommitCallback context
 */
void canvas_remove_framebuffer_callback(
    Canvas* canvas,
    CanvasCommitCallback callback,
    void* context);

/** Get width of bounded UTF-8 string slice in pixels
 *
 * Measures up to len bytes (stopping early at '\0' or '\n') using u8g2's UTF-8
 * decoder and glyph width formula, matching canvas_string_width() on the
 * corresponding null-terminated prefix.
 *
 * @param      canvas  Canvas instance
 * @param      str     UTF-8 string buffer
 * @param      len     Maximum number of bytes to measure
 *
 * @return     width in pixels
 */
uint16_t canvas_string_width_n(Canvas* canvas, const char* str, size_t len);

/** Fit UTF-8 string prefix within max_width pixels in a single pass
 *
 * Scans the string once using u8g2's UTF-8 decoder and glyph width formula.
 * When the full string fits within max_width, returns true and sets *fit_len
 * (if non-NULL) to the measured byte length (up to '\0' or '\n').
 * When the string overflows max_width, stops scanning immediately, sets
 * *fit_len (if non-NULL) to the longest complete UTF-8 prefix byte length
 * fitting within max_width - ellipsis_width (clamped to 0), and returns false.
 *
 * @param      canvas          Canvas instance
 * @param      str             UTF-8 C-string
 * @param      max_width       Maximum width in pixels
 * @param      ellipsis_width  Width in pixels to reserve when overflowing (0 if none)
 * @param[out] fit_len         Optional output for longest fitting prefix byte length
 *
 * @return     true if the full string fits within max_width, false if it overflows
 */
bool canvas_string_fit_width(
    Canvas* canvas,
    const char* str,
    size_t max_width,
    size_t ellipsis_width,
    size_t* fit_len);

static inline void canvas_reset_scroll_overflow(Canvas* canvas) {
    furi_assert(canvas);
    canvas->scroll_overflow = false;
}

static inline bool canvas_has_scroll_overflow(const Canvas* canvas) {
    furi_assert(canvas);
    return canvas->scroll_overflow;
}

#ifdef __cplusplus
}
#endif
