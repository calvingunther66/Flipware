#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <furi.h>
#include <toolbox/protocols/protocol.h>
#include <toolbox/pulse_protocols/pulse_glue.h>
#include <lib/lfrfid/tools/lfrfid_manchester_helper.h>
#include <lib/lfrfid/protocols/lfrfid_protocols.h>
#include <lib/lfrfid/protocols/protocol_viking.h>
#include <lib/lfrfid/protocols/protocol_noralsy.h>
#include <lib/lfrfid/protocols/protocol_gallagher.h>
#include <lib/lfrfid/protocols/protocol_securakey.h>
#include <lib/lfrfid/protocols/protocol_em4100.h>
#include <lib/lfrfid/protocols/protocol_electra.h>
#include <lib/lfrfid/protocols/protocol_insta_fob.h>

#define LF_RFID_READ_TIMING_MULTIPLIER (8U)

static void test_classify_event_bounds(void) {
    const LfrfidManchesterTiming rf32 = LFRFID_MANCHESTER_TIMING_MAKE(128, 256, 60);
    assert(rf32.short_low == 68);
    assert(rf32.short_high == 188);
    assert(rf32.long_low == 196);
    assert(rf32.long_high == 316);

    // Strict lower/upper bounds for short pulses and inverted polarity (!level -> High)
    assert(lfrfid_manchester_classify_event(false, 68, &rf32) == ManchesterEventReset);
    assert(lfrfid_manchester_classify_event(true, 68, &rf32) == ManchesterEventReset);
    assert(lfrfid_manchester_classify_event(false, 69, &rf32) == ManchesterEventShortHigh);
    assert(lfrfid_manchester_classify_event(true, 69, &rf32) == ManchesterEventShortLow);
    assert(lfrfid_manchester_classify_event(false, 128, &rf32) == ManchesterEventShortHigh);
    assert(lfrfid_manchester_classify_event(true, 128, &rf32) == ManchesterEventShortLow);
    assert(lfrfid_manchester_classify_event(false, 187, &rf32) == ManchesterEventShortHigh);
    assert(lfrfid_manchester_classify_event(true, 187, &rf32) == ManchesterEventShortLow);
    assert(lfrfid_manchester_classify_event(false, 188, &rf32) == ManchesterEventReset);
    assert(lfrfid_manchester_classify_event(true, 188, &rf32) == ManchesterEventReset);

    // Gap between short_high and long_low
    assert(lfrfid_manchester_classify_event(false, 192, &rf32) == ManchesterEventReset);
    assert(lfrfid_manchester_classify_event(true, 192, &rf32) == ManchesterEventReset);

    // Strict lower/upper bounds for long pulses
    assert(lfrfid_manchester_classify_event(false, 196, &rf32) == ManchesterEventReset);
    assert(lfrfid_manchester_classify_event(true, 196, &rf32) == ManchesterEventReset);
    assert(lfrfid_manchester_classify_event(false, 197, &rf32) == ManchesterEventLongHigh);
    assert(lfrfid_manchester_classify_event(true, 197, &rf32) == ManchesterEventLongLow);
    assert(lfrfid_manchester_classify_event(false, 256, &rf32) == ManchesterEventLongHigh);
    assert(lfrfid_manchester_classify_event(true, 256, &rf32) == ManchesterEventLongLow);
    assert(lfrfid_manchester_classify_event(false, 315, &rf32) == ManchesterEventLongHigh);
    assert(lfrfid_manchester_classify_event(true, 315, &rf32) == ManchesterEventLongLow);
    assert(lfrfid_manchester_classify_event(false, 316, &rf32) == ManchesterEventReset);
    assert(lfrfid_manchester_classify_event(true, 316, &rf32) == ManchesterEventReset);

    printf("  classify_event_bounds: OK\n");
}

static void test_decode_step_and_buffer(void) {
    const LfrfidManchesterTiming rf32 = LFRFID_MANCHESTER_TIMING_MAKE(128, 256, 60);
    ManchesterState state = ManchesterStateStart1;
    uint8_t buf[2] = {0xAA, 0x55};

    lfrfid_manchester_buffer_reset(&state, buf, sizeof(buf));
    assert(buf[0] == 0 && buf[1] == 0);
    assert(state == ManchesterStateMid1);

    // Out-of-range duration must return false and leave state untouched
    ManchesterState before = state;
    bool bit = true;
    assert(!lfrfid_manchester_decode_step(&state, false, 50, &rf32, &bit));
    assert(state == before);
    assert(!lfrfid_manchester_buffer_feed(&state, buf, sizeof(buf), true, 400, &rf32));
    assert(state == before);
    assert(buf[0] == 0 && buf[1] == 0);

    // From Mid1: ShortHigh (level=false, 128us) advances to Start1 (no bit yet)
    assert(!lfrfid_manchester_buffer_feed(&state, buf, sizeof(buf), false, 128, &rf32));
    assert(state == ManchesterStateStart1);
    // From Start1: ShortLow (level=true, 128us) advances to Mid1 and pushes bit 1
    assert(lfrfid_manchester_buffer_feed(&state, buf, sizeof(buf), true, 128, &rf32));
    assert(state == ManchesterStateMid1);
    assert((buf[1] & 1) == 1);

    // From Mid1: LongHigh (level=false, 256us) advances to Mid0 and pushes bit 0
    assert(lfrfid_manchester_buffer_feed(&state, buf, sizeof(buf), false, 256, &rf32));
    assert(state == ManchesterStateMid0);
    assert((buf[1] & 0x03) == 0x02);

    printf("  decode_step_and_buffer: OK\n");
}

static void test_protocol_roundtrip(
    const ProtocolBase* proto,
    const uint8_t* data,
    size_t max_yields,
    int32_t jitter_us) {
    void* enc = proto->alloc();
    assert(enc != NULL);
    memcpy(proto->get_data(enc), data, proto->data_size);
    assert(proto->encoder.start(enc));

    void* dec = proto->alloc();
    assert(dec != NULL);
    proto->decoder.start(dec);

    PulseGlue* glue = pulse_glue_alloc();
    assert(glue != NULL);

    bool decoded = false;
    for(size_t i = 0; i < max_yields; i++) {
        LevelDuration ld = proto->encoder.yield(enc);
        uint32_t dur_us = level_duration_get_duration(ld) * LF_RFID_READ_TIMING_MULTIPLIER;
        bool pulse_pop = pulse_glue_push(glue, level_duration_get_level(ld), dur_us);

        if(pulse_pop) {
            uint32_t length = 0;
            uint32_t period = 0;
            pulse_glue_pop(glue, &length, &period);

            uint32_t high_dur = (uint32_t)((int32_t)period + jitter_us);
            uint32_t low_dur = (uint32_t)((int32_t)(length - period) - jitter_us);

            if(proto->decoder.feed(dec, true, high_dur)) {
                decoded = true;
                break;
            }
            if(proto->decoder.feed(dec, false, low_dur)) {
                decoded = true;
                break;
            }
        }
    }

    pulse_glue_free(glue);
    assert(decoded);
    assert(memcmp(proto->get_data(dec), data, proto->data_size) == 0);

    proto->free(dec);
    proto->free(enc);
}

static void test_viking(void) {
    const uint8_t data[4] = {0x12, 0x34, 0x56, 0x78};
    test_protocol_roundtrip(&protocol_viking, data, 64 * 2 * 6, 0);
    test_protocol_roundtrip(&protocol_viking, data, 64 * 2 * 6, 25);
    test_protocol_roundtrip(&protocol_viking, data, 64 * 2 * 6, -25);
    printf("  viking: OK\n");
}

static void test_noralsy(void) {
    // Valid Noralsy frame: 12-bit preamble 0xBB0, nibbles + two valid XOR checksums
    // Preamble bytes 0..3: 0xBB, 0x02, 0x14, 0xFF
    // Bytes 4..8 (40 bits): 0x12, 0x34, 0x56, 0x78, 0x9A
    // chk1 = xor of nibbles in bytes 4..8 (10 nibbles): 1^2^3^4^5^6^7^8^9^A = 0xB
    // Byte 9 = (chk1 << 4) | chk2; chk2 = xor of first 19 nibbles (bytes 0..8 + chk1)
    // bytes 0..3 nibbles: B^B^0^2^1^4^F^F = 0x7
    // total first 19 nibbles: 0x7 ^ 0xB ^ 0xB = 0x7
    const uint8_t data[12] = {
        0xBB,
        0x02,
        0x14,
        0xFF,
        0x12,
        0x34,
        0x56,
        0x78,
        0x9A,
        0xB7,
        0x00,
        0x00,
    };
    test_protocol_roundtrip(&protocol_noralsy, data, 96 * 2 * 6, 0);
    test_protocol_roundtrip(&protocol_noralsy, data, 96 * 2 * 6, 20);
    printf("  noralsy: OK\n");
}

static uint32_t reverse_bits_32(uint32_t value) {
    uint32_t reversed = 0;
    for(size_t i = 0; i < 32; i++) {
        reversed = (reversed << 1) | ((value >> i) & 1U);
    }
    return reversed;
}

static void test_gallagher(void) {
    // 8 bytes: region(4b), issue(4b), fc(24b), card(32b)
    // Note: Gallagher encoder/decoder masks FC to 16 bits and CN to 24 bits
    const uint8_t data[8] = {0x35, 0x00, 0x12, 0x34, 0x00, 0x56, 0x78, 0x9A};
    test_protocol_roundtrip(&protocol_gallagher, data, 96 * 2 * 6, 0);
    test_protocol_roundtrip(&protocol_gallagher, data, 96 * 2 * 6, -20);

    // Verify EM4305 write produces exact bit-reversed T5577 payload blocks (bits 95..0)
    const uint8_t write_cases[][8] = {
        {0x35, 0x00, 0x12, 0x34, 0x00, 0x56, 0x78, 0x9A},
        {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01},
        {0xFF, 0x00, 0xFF, 0xFF, 0x00, 0xFF, 0xFF, 0xFF},
    };
    for(size_t i = 0; i < COUNT_OF(write_cases); i++) {
        void* proto = protocol_gallagher.alloc();
        assert(proto != NULL);

        memcpy(protocol_gallagher.get_data(proto), write_cases[i], protocol_gallagher.data_size);
        LFRFIDWriteRequest t5577_req = {.write_type = LFRFIDWriteTypeT5577};
        assert(protocol_gallagher.write_data(proto, &t5577_req));
        assert(t5577_req.t5577.blocks_to_write == 4);

        memcpy(protocol_gallagher.get_data(proto), write_cases[i], protocol_gallagher.data_size);
        LFRFIDWriteRequest em4305_req = {.write_type = LFRFIDWriteTypeEM4305};
        assert(protocol_gallagher.write_data(proto, &em4305_req));
        assert(
            em4305_req.em4305.word[4] == (EM4x05_MODULATION_MANCHESTER | EM4x05_SET_BITRATE(32) |
                                          (7 << EM4x05_MAXBLOCK_SHIFT)));
        assert(em4305_req.em4305.mask == 0xF0);
        assert(em4305_req.em4305.word[5] == reverse_bits_32(t5577_req.t5577.block[1]));
        assert(em4305_req.em4305.word[6] == reverse_bits_32(t5577_req.t5577.block[2]));
        assert(em4305_req.em4305.word[7] == reverse_bits_32(t5577_req.t5577.block[3]));

        protocol_gallagher.free(proto);
    }
    printf("  gallagher: OK\n");
}

static void test_securakey(void) {
    // 26-bit RKKT format: byte0 = 0x00, byte1 = FC (nonzero), bytes2-3 = CN, bytes4-5 = CS
    const uint8_t data_26[6] = {0x00, 0x1B, 0x1F, 0x31, 0x0F, 0x60};
    test_protocol_roundtrip(&protocol_securakey, data_26, 96 * 2 * 6, 0);
    test_protocol_roundtrip(&protocol_securakey, data_26, 96 * 2 * 6, 20);

    // 32-bit RKKT format: top 2 bits zero (14-bit FC), byte0 nonzero
    const uint8_t data_32[6] = {0x02, 0x65, 0x2D, 0xAB, 0x16, 0xE0};
    test_protocol_roundtrip(&protocol_securakey, data_32, 96 * 2 * 6, 0);

    // RKKTH plaintext format: bytes0-1 = 0x00, 0x00, bytes2-5 = 32-bit card number
    const uint8_t data_rkkt_h[6] = {0x00, 0x00, 0x2B, 0x1D, 0x04, 0x4A};
    test_protocol_roundtrip(&protocol_securakey, data_rkkt_h, 64 * 2 * 8, 0);

    printf("  securakey: OK\n");
}

static void test_em4100(void) {
    const uint8_t data[5] = {0x58, 0x00, 0x85, 0x64, 0x02};
    test_protocol_roundtrip(&protocol_em4100, data, 64 * 2 * 8, 0);
    test_protocol_roundtrip(&protocol_em4100, data, 64 * 2 * 8, 40);
    test_protocol_roundtrip(&protocol_em4100_32, data, 64 * 2 * 8, 0);
    test_protocol_roundtrip(&protocol_em4100_32, data, 64 * 2 * 8, 20);
    test_protocol_roundtrip(&protocol_em4100_16, data, 64 * 2 * 8, 0);
    test_protocol_roundtrip(&protocol_em4100_16, data, 64 * 2 * 8, 10);
    printf("  em4100 (RF/64, RF/32, RF/16): OK\n");
}

static void test_electra(void) {
    const uint8_t data[8] = {0x58, 0x00, 0x85, 0x64, 0x02, 0x7E, 0x71, 0xAA};
    test_protocol_roundtrip(&protocol_electra, data, 128 * 2 * 8, 0);
    test_protocol_roundtrip(&protocol_electra, data, 128 * 2 * 8, 40);
    printf("  electra: OK\n");
}

static void test_insta_fob(void) {
    const uint8_t data[8] = {0x00, 0x10, 0x70, 0x60, 0xDE, 0xAD, 0xBE, 0xEF};
    test_protocol_roundtrip(&protocol_insta_fob, data, 256 * 2 * 6, 0);
    test_protocol_roundtrip(&protocol_insta_fob, data, 256 * 2 * 6, 15);
    printf("  insta_fob: OK\n");
}

int main(void) {
    printf("Running lfrfid_manchester_helper host tests...\n");
    test_classify_event_bounds();
    test_decode_step_and_buffer();
    test_viking();
    test_noralsy();
    test_gallagher();
    test_securakey();
    test_em4100();
    test_electra();
    test_insta_fob();
    printf("All lfrfid_manchester_helper host tests passed!\n");
    return 0;
}
