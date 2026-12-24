#pragma once

#include "base.h"

#include <furi.h>
#include <lib/toolbox/manchester_decoder.h>
#include <lib/toolbox/level_duration.h>

#include "../blocks/const.h"
#include "../blocks/decoder.h"
#include "../blocks/encoder.h"
#include "../blocks/generic.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    SomfyDecoderStepReset = 0,
    SomfyDecoderStepCheckPreambula,
    SomfyDecoderStepFoundPreambula,
    SomfyDecoderStepStartDecode,
    SomfyDecoderStepDecoderData,
} SomfyDecoderStep;

typedef struct {
    SubGhzProtocolDecoderBase base;

    SubGhzBlockDecoder decoder;
    SubGhzBlockGeneric generic;

    uint16_t header_count;
    ManchesterState manchester_saved_state;
} SubGhzProtocolSomfyDecoder;

typedef struct {
    const SubGhzBlockConst* timing;
    bool capture_seed;
} SubGhzProtocolSomfyDecoderConfig;

typedef struct {
    uint32_t te_short;
    uint8_t hw_sync_initial;
    uint8_t hw_sync_repeat;
    uint8_t repeat_frames;
    uint32_t inter_frame_silence;
    uint32_t final_silence_adjust;
    uint8_t seed_bits;
} SubGhzProtocolSomfyUploadConfig;

/**
 * Nibble-XOR checksum calculation over a decrypted 56-bit Somfy RTS frame.
 * @param data Decrypted 56-bit frame data
 * @return 4-bit CRC
 */
uint8_t subghz_protocol_somfy_common_crc(uint64_t data);

/**
 * Update a 16-bit Somfy RTS rolling counter using standard multiplier, override,
 * or OFEX (overflow experimental) mode.
 * @param cnt Pointer to rolling counter value
 */
void subghz_protocol_somfy_common_update_rolling_counter(uint32_t* cnt);

/**
 * Pack a 7-byte Somfy RTS frame: compute nibble-XOR checksum into frame[1] low nibble,
 * apply the forward XOR obfuscation chain, and return the 56-bit big-endian result.
 * @param frame0 First byte of plaintext frame (key / key+btn)
 * @param frame1_high_nibble Second byte high nibble (low nibble is filled with checksum)
 * @param cnt 16-bit rolling counter
 * @param serial 24-bit remote serial number
 * @return Obfuscated 56-bit frame
 */
uint64_t subghz_protocol_somfy_common_pack_frame(
    uint8_t frame0,
    uint8_t frame1_high_nibble,
    uint16_t cnt,
    uint32_t serial);

/**
 * Append MSB-first Manchester encoded bits to an encoder upload buffer,
 * merging consecutive pulses of the same level.
 * @param upload Pointer to LevelDuration upload array
 * @param index Current write index in upload (must be > 0)
 * @param data Bitfield containing the bits to emit (MSB at bit_count - 1)
 * @param bit_count Number of bits to emit
 * @param te_short Half-bit duration in microseconds
 * @return Updated write index in upload
 */
size_t subghz_protocol_somfy_common_encoder_append_manchester(
    LevelDuration* upload,
    size_t index,
    uint64_t data,
    uint8_t bit_count,
    uint32_t te_short);

/**
 * Build a complete Somfy RTS encoder upload sequence (wake-up, initial frame,
 * repeat frames, inter-frame silences, and buffer size validation).
 * @param encoder Pointer to SubGhzProtocolBlockEncoder
 * @param generic Pointer to SubGhzBlockGeneric containing data, seed, and data_count_bit
 * @param config Pointer to protocol-specific upload timing and framing config
 * @param tag Log tag for error reporting
 * @return true on success, false if upload exceeds allocated buffer
 */
bool subghz_protocol_somfy_common_encoder_build_upload(
    SubGhzProtocolBlockEncoder* encoder,
    const SubGhzBlockGeneric* generic,
    const SubGhzProtocolSomfyUploadConfig* config,
    const char* tag);

/**
 * Rewind a FlipperFormat stream and update its 8-byte big-endian Key field.
 * @param flipper_format Pointer to FlipperFormat instance
 * @param data 64-bit key value
 * @param tag Log tag for error reporting
 * @return true on success
 */
bool subghz_protocol_somfy_common_update_key(
    FlipperFormat* flipper_format,
    uint64_t data,
    const char* tag);

/**
 * Reset Somfy RTS decoder state machine and Manchester decoder.
 * @param instance Pointer to SubGhzProtocolSomfyDecoder
 */
void subghz_protocol_somfy_common_decoder_reset(SubGhzProtocolSomfyDecoder* instance);

/**
 * Feed a single level/duration sample into the Somfy RTS decoder state machine.
 * @param instance Pointer to SubGhzProtocolSomfyDecoder
 * @param config Pointer to protocol-specific decoder config
 * @param level Signal level (true = high, false = low)
 * @param duration Pulse duration in microseconds
 */
void subghz_protocol_somfy_common_decoder_feed(
    SubGhzProtocolSomfyDecoder* instance,
    const SubGhzProtocolSomfyDecoderConfig* config,
    bool level,
    uint32_t duration);

/**
 * Decrypt a received Somfy RTS 56-bit frame and populate btn, cnt, serial,
 * and custom button state.
 * @param instance Pointer to SubGhzBlockGeneric
 * @param btn_shift Bit shift for the 4-bit button field (48 for Keytis, 44 for Telis)
 * @param max_custom_btn Maximum custom button count for this protocol
 */
void subghz_protocol_somfy_common_parse_remote(
    SubGhzBlockGeneric* instance,
    uint8_t btn_shift,
    uint8_t max_custom_btn);

/**
 * Publish Somfy RTS counter (16-bit) and button (4-bit) metadata to
 * subghz_block_generic_global for Signal Settings UI.
 * @param instance Pointer to SubGhzBlockGeneric
 */
void subghz_protocol_somfy_common_publish_global_state(const SubGhzBlockGeneric* instance);

#ifdef __cplusplus
}
#endif
