#include "t5577.h"
#include <furi.h>
#include <furi_hal_rfid.h>
#include <toolbox/manchester_decoder.h>
#include <stdlib.h>
#include <string.h>

#define T5577_TIMING_WAIT_TIME 400
#define T5577_TIMING_START_GAP 30
#define T5577_TIMING_WRITE_GAP 18
#define T5577_TIMING_DATA_0    24
#define T5577_TIMING_DATA_1    56
#define T5577_TIMING_PROGRAM   700

#define T5577_OPCODE_PAGE_0 0b10
#define T5577_OPCODE_PAGE_1 0b11
#define T5577_OPCODE_RESET  0b00

#define T5577_READ_PULSES_MAX     192
#define T5577_READ_MIN_PULSE_US   24
#define T5577_READ_TIMEOUT_MS     100
#define T5577_READ_POLL_MS        5
#define T5577_READ_RETRIES        2
#define T5577_PULSE_LEVEL_BIT     0x8000U
#define T5577_PULSE_DURATION_MASK 0x7FFFU

static void t5577_start(void) {
    furi_hal_rfid_tim_read_start(125000, 0.5);

    // do not ground the antenna
    furi_hal_rfid_pin_pull_release();
}

static void t5577_stop(void) {
    furi_hal_rfid_tim_read_stop();
    furi_hal_rfid_pins_reset();
}

static void t5577_write_gap(uint32_t gap_time) {
    furi_hal_rfid_tim_read_pause();
    furi_delay_us(gap_time * 8);
    furi_hal_rfid_tim_read_continue();
}

static void t5577_write_bit(bool value) {
    if(value) {
        furi_delay_us(T5577_TIMING_DATA_1 * 8);
    } else {
        furi_delay_us(T5577_TIMING_DATA_0 * 8);
    }
    t5577_write_gap(T5577_TIMING_WRITE_GAP);
}

static void t5577_write_opcode(uint8_t value) {
    t5577_write_bit((value >> 1) & 1);
    t5577_write_bit((value >> 0) & 1);
}

static void t5577_write_reset(void) {
    t5577_write_gap(T5577_TIMING_START_GAP);
    t5577_write_bit(1);
    t5577_write_bit(0);
}

static void t5577_write_block_pass(
    uint8_t page,
    uint8_t block,
    bool lock_bit,
    uint32_t data,
    bool with_pass,
    uint32_t password) {
    furi_delay_us(T5577_TIMING_WAIT_TIME * 8);

    // start gap
    t5577_write_gap(T5577_TIMING_START_GAP);

    // opcode for page
    t5577_write_opcode((page == 1) ? T5577_OPCODE_PAGE_1 : T5577_OPCODE_PAGE_0);

    // password
    if(with_pass) {
        for(uint8_t i = 0; i < 32; i++) {
            t5577_write_bit((password >> (31 - i)) & 1);
        }
    }

    // lock bit
    t5577_write_bit(lock_bit);

    // data
    for(uint8_t i = 0; i < 32; i++) {
        t5577_write_bit((data >> (31 - i)) & 1);
    }

    // block address
    t5577_write_bit((block >> 2) & 1);
    t5577_write_bit((block >> 1) & 1);
    t5577_write_bit((block >> 0) & 1);

    furi_delay_us(T5577_TIMING_PROGRAM * 8);

    furi_delay_us(T5577_TIMING_WAIT_TIME * 8);
    t5577_write_reset();
}

static void t5577_write_block_simple(uint8_t block, bool lock_bit, uint32_t data) {
    t5577_write_block_pass(0, block, lock_bit, data, false, 0);
}

void t5577_write(LFRFIDT5577* data) {
    t5577_start();
    FURI_CRITICAL_ENTER();
    for(size_t i = 0; i < data->blocks_to_write; i++) {
        t5577_write_block_simple(i, false, data->block[i]);
    }
    t5577_write_reset();
    FURI_CRITICAL_EXIT();
    t5577_stop();
}

void t5577_write_with_pass(LFRFIDT5577* data, uint32_t password) {
    t5577_start();
    FURI_CRITICAL_ENTER();
    for(size_t i = 0; i < data->blocks_to_write; i++) {
        t5577_write_block_pass(0, i, false, data->block[i], true, password);
    }
    t5577_write_reset();
    FURI_CRITICAL_EXIT();
    t5577_stop();
}

void t5577_write_with_mask(LFRFIDT5577* data, uint8_t page, bool with_pass, uint32_t password) {
    t5577_start();
    FURI_CRITICAL_ENTER();

    uint8_t mask = data->mask;
    size_t blocks_total = (page == 0) ? T5577_BLOCKS_IN_PAGE_0 : T5577_BLOCKS_IN_PAGE_1;

    // On page 0, write data/password blocks (1..7) before configuration block 0
    // so enabling PWD=1 or changing modulation cannot lock out subsequent writes.
    size_t start_block = (page == 0) ? 1 : 0;
    for(size_t i = start_block; i < blocks_total; i++) {
        if(!(mask & (1U << i))) continue;
        t5577_write_block_pass(page, i, false, data->block[i], with_pass, password);
    }
    if(page == 0 && (mask & 1U)) {
        t5577_write_block_pass(page, 0, false, data->block[0], with_pass, password);
    }
    t5577_write_reset();
    FURI_CRITICAL_EXIT();
    t5577_stop();
}

typedef struct {
    uint16_t pulses[T5577_READ_PULSES_MAX];
    volatile size_t count;
    uint32_t last_high;
    bool has_high;
} T5577ReadCaptureCtx;

static void t5577_send_read_cmd(uint8_t page, uint8_t block, bool with_pass, uint32_t password) {
    furi_delay_us(T5577_TIMING_WAIT_TIME * 8);
    t5577_write_gap(T5577_TIMING_START_GAP);
    t5577_write_opcode((page == 1) ? T5577_OPCODE_PAGE_1 : T5577_OPCODE_PAGE_0);

    if(with_pass) {
        for(uint8_t i = 0; i < 32; i++) {
            t5577_write_bit((password >> (31 - i)) & 1);
        }
    }

    // Lock bit is always 0 for Direct Access read
    t5577_write_bit(false);
    t5577_write_bit((block >> 2) & 1);
    t5577_write_bit((block >> 1) & 1);
    t5577_write_bit((block >> 0) & 1);
}

static void t5577_read_capture_cb(bool level, uint32_t duration, void* context) {
    T5577ReadCaptureCtx* ctx = context;
    if(ctx->count >= T5577_READ_PULSES_MAX) return;

    uint32_t pulse_us;
    if(level) {
        ctx->last_high = duration;
        ctx->has_high = true;
        pulse_us = duration;
    } else {
        if(!ctx->has_high || duration <= ctx->last_high) return;
        pulse_us = duration - ctx->last_high;
        ctx->has_high = false;
    }

    if(pulse_us < T5577_READ_MIN_PULSE_US) return;
    if(pulse_us > T5577_PULSE_DURATION_MASK) pulse_us = T5577_PULSE_DURATION_MASK;

    ctx->pulses[ctx->count++] =
        (uint16_t)((level ? T5577_PULSE_LEVEL_BIT : 0U) | (uint16_t)pulse_us);
}

static bool t5577_demod_manchester(const uint16_t* pulses, size_t count, uint32_t* out_data) {
    static const uint16_t half_bits[] = {512, 400, 256, 200, 160, 128, 64, 32};

    for(size_t b = 0; b < sizeof(half_bits) / sizeof(half_bits[0]); b++) {
        uint16_t hb = half_bits[b];
        uint16_t jitter = (uint16_t)((hb * 3U) / 16U);
        uint16_t short_lo = hb - jitter;
        uint16_t short_hi = hb + jitter;
        uint16_t long_lo = (uint16_t)(hb * 2U - jitter);
        uint16_t long_hi = (uint16_t)(hb * 2U + jitter);

        ManchesterState state = ManchesterStateMid1;
        uint64_t acc = 0;
        uint32_t prev_st_word = 0;
        bool has_prev_st = false;
        uint8_t bits = 0;

        for(size_t i = 0; i < count; i++) {
            bool level = (pulses[i] & T5577_PULSE_LEVEL_BIT) != 0;
            uint16_t dur = pulses[i] & T5577_PULSE_DURATION_MASK;
            ManchesterEvent ev = ManchesterEventReset;

            if(dur >= short_lo && dur <= short_hi) {
                ev = !level ? ManchesterEventShortHigh : ManchesterEventShortLow;
            } else if(dur >= long_lo && dur <= long_hi) {
                ev = !level ? ManchesterEventLongHigh : ManchesterEventLongLow;
            }

            if(ev == ManchesterEventReset) {
                if(bits == 32) {
                    uint32_t word = (uint32_t)(acc & 0xFFFFFFFFU);
                    if(has_prev_st && prev_st_word == word) {
                        *out_data = word;
                        return true;
                    }
                    prev_st_word = word;
                    has_prev_st = true;
                }
                acc = 0;
                bits = 0;
                continue;
            }

            if(bits == 0) {
                if(ev == ManchesterEventShortLow) {
                    state = ManchesterStateStart1;
                } else if(ev == ManchesterEventShortHigh) {
                    state = ManchesterStateStart0;
                } else if(ev == ManchesterEventLongLow) {
                    state = ManchesterStateMid0;
                } else {
                    state = ManchesterStateMid1;
                }
            }

            bool bit = false;
            if(manchester_advance(state, ev, &state, &bit)) {
                acc = (acc << 1) | (bit ? 1ULL : 0ULL);
                if(bits < 64) bits++;
                if(bits == 64) {
                    uint32_t hi = (uint32_t)(acc >> 32);
                    uint32_t lo = (uint32_t)(acc & 0xFFFFFFFFU);
                    if(hi == lo) {
                        *out_data = lo;
                        return true;
                    }
                }
            }
        }
    }

    return false;
}

bool t5577_read_block(
    uint8_t page,
    uint8_t block,
    bool with_pass,
    uint32_t password,
    uint32_t* data) {
    if(!data || page > 1) return false;
    uint8_t max_blocks = (page == 0) ? T5577_BLOCKS_IN_PAGE_0 : T5577_BLOCKS_IN_PAGE_1;
    if(block >= max_blocks) return false;

    T5577ReadCaptureCtx* ctx = malloc(sizeof(T5577ReadCaptureCtx));
    if(!ctx) return false;

    bool ok = false;
    for(uint8_t attempt = 0; attempt < T5577_READ_RETRIES && !ok; attempt++) {
        memset(ctx, 0, sizeof(*ctx));

        t5577_start();
        FURI_CRITICAL_ENTER();
        t5577_send_read_cmd(page, block, with_pass, password);
        FURI_CRITICAL_EXIT();

        furi_hal_rfid_pin_pull_pulldown();
        furi_hal_rfid_tim_read_capture_start(t5577_read_capture_cb, ctx);

        for(uint32_t elapsed = 0;
            elapsed < T5577_READ_TIMEOUT_MS && ctx->count < T5577_READ_PULSES_MAX;
            elapsed += T5577_READ_POLL_MS) {
            furi_delay_ms(T5577_READ_POLL_MS);
        }

        furi_hal_rfid_tim_read_capture_stop();
        t5577_stop();

        ok = t5577_demod_manchester(ctx->pulses, ctx->count, data);
    }

    free(ctx);
    return ok;
}

bool t5577_read_page(LFRFIDT5577* data, uint8_t page, bool with_pass, uint32_t password) {
    if(!data || page > 1) return false;

    memset(data->block, 0, sizeof(data->block));
    data->mask = 0;
    size_t blocks_total = (page == 0) ? T5577_BLOCKS_IN_PAGE_0 : T5577_BLOCKS_IN_PAGE_1;
    data->blocks_to_write = blocks_total;

    for(size_t i = 0; i < blocks_total; i++) {
        if(t5577_read_block(page, (uint8_t)i, with_pass, password, &data->block[i])) {
            data->mask |= (uint8_t)(1U << i);
        }
    }

    return data->mask != 0;
}
