#pragma once
/*
 * The waveform. The dotted line in the middle is the cursor: Left and Right
 * move the capture under it, or go to the next edge when held. Up and Down
 * zoom, or choose the channel to measure when held. A long OK puts a mark at
 * the cursor to measure from.
 */
#include "../helpers/bench_decoders.h"

#include <gui/view.h>

typedef struct WaveView WaveView;
typedef void (*WaveViewCallback)(void* context); // OK was pressed

WaveView* wave_view_alloc(void);
void wave_view_free(WaveView* wave);
View* wave_view_get_view(WaveView* wave);
void wave_view_set_callback(WaveView* wave, WaveViewCallback callback, void* context);

// Shows a new capture, all of it. Both must stay until the next call; NULL and
// NULL let go of them.
void wave_view_set_capture(
    WaveView* wave,
    const BenchCapture* capture,
    const BenchDecoded* decoded);
// The channel to measure
uint8_t wave_view_get_channel(WaveView* wave);
uint32_t wave_view_get_cursor(WaveView* wave);
// Moves the cursor there and zooms so that about this many samples show;
// 0 leaves the zoom.
void wave_view_go_to(WaveView* wave, uint32_t sample, uint32_t samples);
