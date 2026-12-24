#include "t5577_sniffer.h"

#include <lib/lfrfid/tools/t5577.h>
#include <string.h>

// T5577 downlink timing bounds (1 fc = 8 us at 125 kHz)
// Start gap: 10..50 fc (80..400 us), Write gap: 8..30 fc (64..240 us)
#define T5577_SNIFF_GAP_MIN_US  50U
#define T5577_SNIFF_GAP_MAX_US  450U
// Data '0': ~24 fc (192 us), Data '1': ~56 fc (448 us), threshold ~40 fc (320 us)
#define T5577_SNIFF_BIT0_MIN_US 100U
#define T5577_SNIFF_BIT0_MAX_US 320U
#define T5577_SNIFF_BIT1_MAX_US 620U

static uint32_t t5577_sniffer_bits_u32(const uint8_t* bits, size_t offset, size_t len) {
    uint32_t val = 0;
    for(size_t i = 0; i < len; i++) {
        val = (val << 1) | (bits[offset + i] & 1U);
    }
    return val;
}

static bool t5577_sniffer_finalize(T5577SnifferDecoder* dec, T5577SniffedFrame* out) {
    bool found = false;

    if(dec->in_frame && dec->bit_count == 70U) {
        // 70-bit Password-Mode Write:
        // [0..1] opcode (10=page 0, 11=page 1), [2..33] password,
        // [34] lock, [35..66] data, [67..69] block address
        uint8_t opcode = (uint8_t)t5577_sniffer_bits_u32(dec->bits, 0, 2);
        if(opcode == 0b10U || opcode == 0b11U) {
            uint8_t page = (opcode == 0b11U) ? 1U : 0U;
            uint8_t block = (uint8_t)t5577_sniffer_bits_u32(dec->bits, 67, 3);
            if(page == 0U || block < T5577_BLOCKS_IN_PAGE_1) {
                if(out) {
                    out->password = t5577_sniffer_bits_u32(dec->bits, 2, 32);
                    out->data = t5577_sniffer_bits_u32(dec->bits, 35, 32);
                    out->page = page;
                    out->block = block;
                    out->from_pwd_mode = true;
                }
                found = true;
            }
        }
        dec->has_pending_block7 = false;
    } else if(dec->in_frame && dec->bit_count == 38U) {
        // 38-bit Standard Write (unprotected tag):
        // [0..1] opcode, [2] lock, [3..34] data, [35..37] block address
        uint8_t opcode = (uint8_t)t5577_sniffer_bits_u32(dec->bits, 0, 2);
        if(opcode == 0b10U) {
            uint8_t block = (uint8_t)t5577_sniffer_bits_u32(dec->bits, 35, 3);
            uint32_t data = t5577_sniffer_bits_u32(dec->bits, 3, 32);
            if(block == 7U) {
                dec->pending_block7 = data;
                dec->has_pending_block7 = true;
            } else if(block == 0U && dec->has_pending_block7 && (data & LFRFID_T5577_PWD)) {
                if(out) {
                    out->password = dec->pending_block7;
                    out->data = data;
                    out->page = 0U;
                    out->block = 0U;
                    out->from_pwd_mode = false;
                }
                dec->has_pending_block7 = false;
                found = true;
            }
        }
    }

    dec->in_frame = false;
    dec->bit_count = 0;
    return found;
}

void t5577_sniffer_reset(T5577SnifferDecoder* dec) {
    if(!dec) return;
    memset(dec, 0, sizeof(*dec));
}

bool t5577_sniffer_feed_pulse(
    T5577SnifferDecoder* dec,
    bool level,
    uint32_t duration_us,
    T5577SniffedFrame* out) {
    if(!dec) return false;

    if(!level) {
        // Carrier OFF (gap)
        if(duration_us >= T5577_SNIFF_GAP_MIN_US && duration_us <= T5577_SNIFF_GAP_MAX_US) {
            if(!dec->in_frame) {
                dec->in_frame = true;
                dec->bit_count = 0;
            }
            return false;
        }
        // Gap out of range (noise or carrier loss): finalize any accumulated frame
        return t5577_sniffer_finalize(dec, out);
    }

    // Carrier ON (high)
    if(!dec->in_frame) {
        return false;
    }

    if(duration_us >= T5577_SNIFF_BIT0_MIN_US && duration_us <= T5577_SNIFF_BIT1_MAX_US) {
        if(dec->bit_count < T5577_SNIFFER_MAX_BITS) {
            dec->bits[dec->bit_count++] = (duration_us > T5577_SNIFF_BIT0_MAX_US) ? 1U : 0U;
        } else {
            // Too many bits; discard frame
            dec->in_frame = false;
            dec->bit_count = 0;
        }
        return false;
    }

    // Long carrier ON (>620 us, e.g. programming pause) or short glitch (<100 us): end frame
    if(duration_us > T5577_SNIFF_BIT1_MAX_US) {
        return t5577_sniffer_finalize(dec, out);
    }

    // Short noise spike: abort current frame
    dec->in_frame = false;
    dec->bit_count = 0;
    return false;
}

bool t5577_sniffer_flush(T5577SnifferDecoder* dec, T5577SniffedFrame* out) {
    if(!dec) return false;
    return t5577_sniffer_finalize(dec, out);
}

void t5577_sniff_session_reset(T5577SniffSession* session) {
    if(!session) return;
    memset(session, 0, sizeof(*session));
}

T5577SniffSessionAddResult t5577_sniff_session_add(T5577SniffSession* session, uint32_t password) {
    if(!session) return T5577SniffSessionAddFull;

    for(size_t i = 0; i < session->count; i++) {
        if(session->passwords[i] == password) {
            return T5577SniffSessionAddDuplicate;
        }
    }

    if(session->count >= T5577_SNIFF_SESSION_CAPACITY) {
        return T5577SniffSessionAddFull;
    }

    session->passwords[session->count++] = password;
    return T5577SniffSessionAddQueued;
}
