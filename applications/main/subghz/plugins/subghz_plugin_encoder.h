#pragma once

/**
 * @file subghz_plugin_encoder.h
 * @brief Leaves the encoders out of the receive-only build of a protocol plugin.
 *
 * The remote bundles are built twice from the same sources: `subghz_plugin_<id>.fal` with
 * everything, and `subghz_plugin_<id>_rx.fal` with SUBGHZ_PLUGIN_RX_ONLY defined, where nothing
 * refers to the encoders any more and the linker drops them. Receiving loads the second one, which
 * takes about a third less RAM, and sending loads the first. See documentation/SubGhzPlugins.md.
 */

#include <lib/subghz/types.h>

#ifdef SUBGHZ_PLUGIN_RX_ONLY
/**
 * Stands in for every encoder of the bundle. It has a deserialize function, which is how the app
 * sees that the protocol can be sent, but it cannot be allocated.
 */
extern const SubGhzProtocolEncoder subghz_plugin_rx_only_encoder;
#define SUBGHZ_PLUGIN_ENCODER(encoder) (&subghz_plugin_rx_only_encoder)
#else
#define SUBGHZ_PLUGIN_ENCODER(encoder) (&encoder)
#endif
