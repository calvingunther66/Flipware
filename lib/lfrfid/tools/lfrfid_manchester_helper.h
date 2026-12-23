#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <toolbox/manchester_decoder.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint16_t short_low;
    uint16_t short_high;
    uint16_t long_low;
    uint16_t long_high;
} LfrfidManchesterTiming;

#define LFRFID_MANCHESTER_TIMING_MAKE(short_time, long_time, jitter_time) \
    {                                                                     \
        .short_low = (short_time) - (jitter_time),                        \
        .short_high = (short_time) + (jitter_time),                       \
        .long_low = (long_time) - (jitter_time),                          \
        .long_high = (long_time) + (jitter_time),                         \
    }

/**
 * @brief Classify an LF RFID pulse duration and level into a ManchesterEvent.
 *
 * Uses strict lower/upper bounds (duration > low && duration < high) and
 * inverted level polarity (!level maps to High events).
 *
 * @param level Demodulated signal level.
 * @param duration Pulse duration in microseconds.
 * @param timing Short and long pulse timing bounds.
 * @return ManchesterEvent Classified event, or ManchesterEventReset if out of range.
 */
ManchesterEvent lfrfid_manchester_classify_event(
    bool level,
    uint32_t duration,
    const LfrfidManchesterTiming* timing);

/**
 * @brief Classify a pulse and advance the Manchester decoder state machine.
 *
 * Skips ManchesterEventReset without modifying the decoder state.
 *
 * @param state Pointer to the Manchester decoder state to update.
 * @param level Demodulated signal level.
 * @param duration Pulse duration in microseconds.
 * @param timing Short and long pulse timing bounds.
 * @param data_out Output pointer receiving the decoded bit when returning true.
 * @return true if a decoded bit was produced, false otherwise.
 */
bool lfrfid_manchester_decode_step(
    ManchesterState* state,
    bool level,
    uint32_t duration,
    const LfrfidManchesterTiming* timing,
    bool* data_out);

/**
 * @brief Reset a byte-buffer Manchester decoder state and zero its bit buffer.
 *
 * @param state Pointer to the Manchester decoder state to reset.
 * @param encoded_data Byte buffer to clear.
 * @param encoded_data_size Size of encoded_data in bytes.
 */
void lfrfid_manchester_buffer_reset(
    ManchesterState* state,
    uint8_t* encoded_data,
    size_t encoded_data_size);

/**
 * @brief Decode one pulse and push any produced bit into a byte buffer.
 *
 * @param state Pointer to the Manchester decoder state.
 * @param encoded_data Byte buffer receiving decoded bits via bit_lib_push_bit.
 * @param encoded_data_size Size of encoded_data in bytes.
 * @param level Demodulated signal level.
 * @param duration Pulse duration in microseconds.
 * @param timing Short and long pulse timing bounds.
 * @return true if a bit was decoded and pushed into encoded_data, false otherwise.
 */
bool lfrfid_manchester_buffer_feed(
    ManchesterState* state,
    uint8_t* encoded_data,
    size_t encoded_data_size,
    bool level,
    uint32_t duration,
    const LfrfidManchesterTiming* timing);

#ifdef __cplusplus
}
#endif
