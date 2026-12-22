#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <toolbox/level_duration.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    LfrfidPskMode1,
    LfrfidPskMode2,
} LfrfidPskMode;

typedef struct {
    uint8_t data_index;
    uint8_t bit_clock_index;
    bool last_bit;
    bool current_polarity;
    bool pulse_phase;
} LfrfidPskEncoder;

typedef bool (*LfrfidPskCanBeDecoded)(const uint8_t* data);
typedef void (*LfrfidPskDecoderSave)(uint8_t* data_to, const uint8_t* data_from);

typedef struct {
    uint32_t us_per_bit;
    size_t encoded_bit_size;
    size_t encoded_data_size;
    LfrfidPskCanBeDecoded can_be_decoded;
    LfrfidPskDecoderSave save;
    const char* log_tag;
} LfrfidPskDecoderConfig;

/**
 * @brief Initialize PSK encoder state for PSK1 or PSK2 carrier modulation.
 *
 * @param encoder Value-embedded encoder state to initialize.
 * @param encoded_data Encoded bit buffer to modulate.
 * @param encoded_bit_size Number of bits in encoded_data.
 * @param mode PSK modulation mode (LfrfidPskMode1 or LfrfidPskMode2).
 */
void lfrfid_psk_encoder_start(
    LfrfidPskEncoder* encoder,
    const uint8_t* encoded_data,
    size_t encoded_bit_size,
    LfrfidPskMode mode);

/**
 * @brief Yield the next carrier half-cycle LevelDuration for PSK1 or PSK2 modulation.
 *
 * @param encoder Value-embedded encoder state.
 * @param encoded_data Encoded bit buffer being modulated.
 * @param encoded_bit_size Number of bits in encoded_data.
 * @param pulses_per_bit Carrier pulses per data bit.
 * @param mode PSK modulation mode (LfrfidPskMode1 or LfrfidPskMode2).
 * @return LevelDuration Next half-cycle level and duration.
 */
LevelDuration lfrfid_psk_encoder_yield(
    LfrfidPskEncoder* encoder,
    const uint8_t* encoded_data,
    size_t encoded_bit_size,
    uint8_t pulses_per_bit,
    LfrfidPskMode mode);

/**
 * @brief Feed a demodulated level/duration sample into PSK shift-register buffers.
 *
 * Processes positive and negative polarity buffers when duration > us_per_bit / 2.
 * When corrupted_positive and corrupted_negative are non-NULL and duration > us_per_bit / 4,
 * also applies the +-120us phase-shift correction and feeds both corrupted buffers.
 *
 * @param config Protocol-specific PSK decoder descriptor.
 * @param positive Positive polarity shift-register buffer.
 * @param negative Negative polarity shift-register buffer.
 * @param corrupted_positive Optional phase-shifted positive buffer (may be NULL).
 * @param corrupted_negative Optional phase-shifted negative buffer (may be NULL).
 * @param output_data Protocol decoded data output buffer.
 * @param level Demodulated signal level.
 * @param duration Pulse duration in microseconds.
 * @return true if a valid frame was decoded and saved to output_data.
 */
bool lfrfid_psk_decoder_feed(
    const LfrfidPskDecoderConfig* config,
    uint8_t* positive,
    uint8_t* negative,
    uint8_t* corrupted_positive,
    uint8_t* corrupted_negative,
    uint8_t* output_data,
    bool level,
    uint32_t duration);

#ifdef __cplusplus
}
#endif
