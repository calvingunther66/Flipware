#pragma once

#include "encoder.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Yield next LevelDuration from a SubGhzProtocolBlockEncoder.
 * @param encoder Pointer to a SubGhzProtocolBlockEncoder instance
 * @return LevelDuration sample or reset when stopped
 */
LevelDuration subghz_protocol_blocks_encoder_yield(SubGhzProtocolBlockEncoder* encoder);

#ifdef __cplusplus
}
#endif
