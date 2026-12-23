#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define T5577_SNIFFER_MAX_BITS 72U

typedef struct {
    uint32_t password;
    uint32_t data;
    uint8_t page;
    uint8_t block;
    bool from_pwd_mode;
} T5577SniffedFrame;

typedef struct {
    bool in_frame;
    uint8_t bits[T5577_SNIFFER_MAX_BITS];
    size_t bit_count;

    // Track 38-bit unprotected block 7 write followed by block 0 with PWD=1
    bool has_pending_block7;
    uint32_t pending_block7;
} T5577SnifferDecoder;

/** Reset decoder state. */
void t5577_sniffer_reset(T5577SnifferDecoder* dec);

/** Feed a single demodulated envelope pulse into the T5577 downlink decoder.
 *  @param dec         Decoder instance
 *  @param level       true = carrier ON (high), false = carrier gap (low)
 *  @param duration_us Pulse duration in microseconds
 *  @param[out] out    Populated when a password-bearing frame is decoded
 *  @return true if a password was decoded into *out
 */
bool t5577_sniffer_feed_pulse(
    T5577SnifferDecoder* dec,
    bool level,
    uint32_t duration_us,
    T5577SniffedFrame* out);

/** Flush any in-progress frame after an idle timeout (no edges for >2 ms).
 *  @return true if a password was decoded into *out
 */
bool t5577_sniffer_flush(T5577SnifferDecoder* dec, T5577SniffedFrame* out);

#ifdef __cplusplus
}
#endif
