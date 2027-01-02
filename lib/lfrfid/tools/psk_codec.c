#include "psk_codec.h"

#include <furi.h>
#include <bit_lib/bit_lib.h>

#define LFRFID_PSK_CORRUPTED_PHASE_SHIFT_US (120U)

void lfrfid_psk_encoder_start(
    LfrfidPskEncoder* encoder,
    const uint8_t* encoded_data,
    size_t encoded_bit_size,
    LfrfidPskMode mode) {
    if(mode == LfrfidPskMode1) {
        encoder->last_bit = bit_lib_get_bit(encoded_data, encoded_bit_size - 1);
    } else {
        encoder->last_bit = false;
    }

    encoder->data_index = 0;
    encoder->current_polarity = true;
    encoder->pulse_phase = true;
    encoder->bit_clock_index = 0;
}

LevelDuration lfrfid_psk_encoder_yield(
    LfrfidPskEncoder* encoder,
    const uint8_t* encoded_data,
    size_t encoded_bit_size,
    uint8_t pulses_per_bit,
    LfrfidPskMode mode) {
    LevelDuration level_duration;

    if(encoder->pulse_phase) {
        level_duration = level_duration_make(encoder->current_polarity, 1);
        encoder->pulse_phase = false;
    } else {
        level_duration = level_duration_make(!encoder->current_polarity, 1);
        encoder->pulse_phase = true;

        encoder->bit_clock_index++;
        if(encoder->bit_clock_index >= pulses_per_bit) {
            encoder->bit_clock_index = 0;

            bool current_bit = bit_lib_get_bit(encoded_data, encoder->data_index);

            if(mode == LfrfidPskMode1) {
                if(current_bit != encoder->last_bit) {
                    encoder->current_polarity = !encoder->current_polarity;
                }
                encoder->last_bit = current_bit;
            } else {
                if(current_bit) {
                    encoder->current_polarity = !encoder->current_polarity;
                }
            }

            bit_lib_increment_index(encoder->data_index, encoded_bit_size);
        }
    }

    return level_duration;
}

static bool lfrfid_psk_decoder_feed_buffer(
    const LfrfidPskDecoderConfig* config,
    bool polarity,
    uint32_t time,
    uint8_t* data) {
    time += (config->us_per_bit / 2);

    size_t bit_count = (time / config->us_per_bit);
    bool result = false;

    // A PSK2 frame with a single 1 in it keeps the phase for exactly one frame
    if(bit_count <= config->encoded_bit_size) {
        for(size_t i = 0; i < bit_count; i++) {
            bit_lib_push_bit(data, config->encoded_data_size, polarity);
            if(config->can_be_decoded(data)) {
                result = true;
                break;
            }
        }
    }

    return result;
}

bool lfrfid_psk_decoder_feed(
    const LfrfidPskDecoderConfig* config,
    uint8_t* positive,
    uint8_t* negative,
    uint8_t* corrupted_positive,
    uint8_t* corrupted_negative,
    uint8_t* output_data,
    bool level,
    uint32_t duration) {
    if(duration > (config->us_per_bit / 2)) {
        if(lfrfid_psk_decoder_feed_buffer(config, level, duration, positive)) {
            config->save(output_data, positive);
            if(config->log_tag) {
                FURI_LOG_D(config->log_tag, "Positive");
            }
            return true;
        }

        if(lfrfid_psk_decoder_feed_buffer(config, !level, duration, negative)) {
            config->save(output_data, negative);
            if(config->log_tag) {
                FURI_LOG_D(config->log_tag, "Negative");
            }
            return true;
        }
    }

    if(corrupted_positive && corrupted_negative && (duration > (config->us_per_bit / 4))) {
        // Try to decode wrong phase synced data
        if(level) {
            duration += LFRFID_PSK_CORRUPTED_PHASE_SHIFT_US;
        } else {
            if(duration > LFRFID_PSK_CORRUPTED_PHASE_SHIFT_US) {
                duration -= LFRFID_PSK_CORRUPTED_PHASE_SHIFT_US;
            }
        }

        if(lfrfid_psk_decoder_feed_buffer(config, level, duration, corrupted_positive)) {
            config->save(output_data, corrupted_positive);
            if(config->log_tag) {
                FURI_LOG_D(config->log_tag, "Positive Corrupted");
            }
            return true;
        }

        if(lfrfid_psk_decoder_feed_buffer(config, !level, duration, corrupted_negative)) {
            config->save(output_data, corrupted_negative);
            if(config->log_tag) {
                FURI_LOG_D(config->log_tag, "Negative Corrupted");
            }
            return true;
        }
    }

    return false;
}
