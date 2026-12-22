#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <furi.h>
#include <toolbox/protocols/protocol.h>
#include <lib/lfrfid/protocols/lfrfid_protocols.h>
#include <lib/lfrfid/protocols/protocol_idteck.h>
#include <lib/lfrfid/protocols/protocol_indala26.h>
#include <lib/lfrfid/protocols/protocol_indala224.h>
#include <lib/lfrfid/protocols/protocol_keri.h>
#include <lib/lfrfid/protocols/protocol_nexwatch.h>

#define PSK_US_PER_BIT                (255U)
#define PSK_YIELDS_PER_BIT            (32U)
#define PSK_CORRUPTED_PHASE_OFFSET_US (140U)

static void verify_carrier_pattern(
    const ProtocolBase* proto,
    const uint8_t* data,
    size_t bits_per_frame,
    size_t frames,
    bool* bit_levels_out) {
    void* inst = proto->alloc();
    assert(inst != NULL);
    memcpy(proto->get_data(inst), data, proto->data_size);
    assert(proto->encoder.start(inst));

    const size_t total_bits = bits_per_frame * frames;
    for(size_t bit = 0; bit < total_bits; bit++) {
        LevelDuration first = proto->encoder.yield(inst);
        bool pol = level_duration_get_level(first);
        assert(level_duration_get_duration(first) == 1);
        bit_levels_out[bit] = pol;

        for(size_t half = 1; half < PSK_YIELDS_PER_BIT; half++) {
            LevelDuration ld = proto->encoder.yield(inst);
            bool expected_level = (half % 2 == 0) ? pol : !pol;
            assert(level_duration_get_level(ld) == expected_level);
            assert(level_duration_get_duration(ld) == 1);
        }
    }

    proto->free(inst);
}

static void test_protocol_roundtrip(
    const ProtocolBase* proto,
    const uint8_t* data,
    size_t bits_per_frame,
    size_t frames,
    bool invert_polarity,
    bool corrupted_phase) {
    const size_t total_bits = bits_per_frame * frames;
    bool* bit_levels = malloc(total_bits);
    assert(bit_levels != NULL);

    verify_carrier_pattern(proto, data, bits_per_frame, frames, bit_levels);

    void* inst = proto->alloc();
    assert(inst != NULL);
    proto->decoder.start(inst);

    bool decoded = false;
    size_t i = 0;
    while(i < total_bits) {
        bool cur = bit_levels[i];
        size_t run = 1;
        while(i + run < total_bits && bit_levels[i + run] == cur) {
            run++;
        }

        bool feed_level = invert_polarity ? !cur : cur;
        uint32_t duration = (uint32_t)(run * PSK_US_PER_BIT);
        if(corrupted_phase) {
            if(feed_level) {
                duration -= PSK_CORRUPTED_PHASE_OFFSET_US;
            } else {
                duration += PSK_CORRUPTED_PHASE_OFFSET_US;
            }
        }

        if(proto->decoder.feed(inst, feed_level, duration)) {
            decoded = true;
            break;
        }

        i += run;
    }

    free(bit_levels);
    assert(decoded);
    assert(memcmp(proto->get_data(inst), data, proto->data_size) == 0);
    proto->free(inst);
}

static void test_indala26(void) {
    const uint8_t data[4] = {0x9E, 0x05, 0x55, 0x60};
    test_protocol_roundtrip(&protocol_indala26, data, 64, 3, false, false);
    test_protocol_roundtrip(&protocol_indala26, data, 64, 3, true, false);
    test_protocol_roundtrip(&protocol_indala26, data, 64, 3, false, true);
    test_protocol_roundtrip(&protocol_indala26, data, 64, 3, true, true);

    void* inst = protocol_indala26.alloc();
    memcpy(protocol_indala26.get_data(inst), data, sizeof(data));
    LFRFIDWriteRequest req = {.write_type = LFRFIDWriteTypeT5577};
    assert(protocol_indala26.write_data(inst, &req));
    assert(req.t5577.blocks_to_write == 3);
    protocol_indala26.free(inst);
    printf("  indala26: OK\n");
}

static void test_indala224(void) {
    const uint8_t data[28] = {
        0x80, 0x00, 0x00, 0x01, 0xB2, 0x35, 0x23, 0xA6, 0xC2, 0xE3, 0x1E, 0xBA, 0x3C, 0xBE,
        0xE4, 0xAF, 0xB3, 0xC6, 0xAD, 0x1F, 0xCF, 0x64, 0x93, 0x93, 0x92, 0x8C, 0x14, 0xE5,
    };
    test_protocol_roundtrip(&protocol_indala224, data, 224, 3, false, false);
    test_protocol_roundtrip(&protocol_indala224, data, 224, 3, true, false);

    // Phase-alternating PSK2 card (odd number of 1-bits, max run < 224 bits)
    uint8_t alt_data[28] = {0x80};
    alt_data[14] = 0x03;
    bool bit_levels[224 * 3];
    verify_carrier_pattern(&protocol_indala224, alt_data, 224, 3, bit_levels);
    assert(bit_levels[0] != bit_levels[224]);
    test_protocol_roundtrip(&protocol_indala224, alt_data, 224, 3, false, false);
    test_protocol_roundtrip(&protocol_indala224, alt_data, 224, 3, true, false);

    // Indala224 uses 2-buffer decode only (no corrupted phase buffers), so verify
    // corrupted phase-shifted input does not decode.
    void* inst = protocol_indala224.alloc();
    protocol_indala224.decoder.start(inst);
    bool decoded = false;
    size_t i = 0;
    while(i < 224 * 3) {
        bool cur = bit_levels[i];
        size_t run = 1;
        while(i + run < 224 * 3 && bit_levels[i + run] == cur) {
            run++;
        }
        uint32_t duration = (uint32_t)(run * PSK_US_PER_BIT);
        duration = cur ? (duration - PSK_CORRUPTED_PHASE_OFFSET_US) :
                         (duration + PSK_CORRUPTED_PHASE_OFFSET_US);
        if(protocol_indala224.decoder.feed(inst, cur, duration)) {
            decoded = true;
            break;
        }
        i += run;
    }
    assert(!decoded);
    protocol_indala224.free(inst);
    printf("  indala224: OK\n");
}

static void test_idteck(void) {
    const uint8_t data[8] = {0x49, 0x44, 0x54, 0x4B, 0x35, 0x1F, 0xBE, 0x4B};
    test_protocol_roundtrip(&protocol_idteck, data, 64, 3, false, false);
    test_protocol_roundtrip(&protocol_idteck, data, 64, 3, true, false);
    test_protocol_roundtrip(&protocol_idteck, data, 64, 3, false, true);
    test_protocol_roundtrip(&protocol_idteck, data, 64, 3, true, true);

    void* inst = protocol_idteck.alloc();
    memcpy(protocol_idteck.get_data(inst), data, sizeof(data));
    LFRFIDWriteRequest req = {.write_type = LFRFIDWriteTypeT5577};
    assert(protocol_idteck.write_data(inst, &req));
    assert(req.t5577.blocks_to_write == 3);
    protocol_idteck.free(inst);
    printf("  idteck: OK\n");
}

static void test_keri(void) {
    const uint8_t data[4] = {0x81, 0x23, 0x45, 0x67};
    test_protocol_roundtrip(&protocol_keri, data, 64, 3, false, false);
    test_protocol_roundtrip(&protocol_keri, data, 64, 3, true, false);
    test_protocol_roundtrip(&protocol_keri, data, 64, 3, false, true);
    test_protocol_roundtrip(&protocol_keri, data, 64, 3, true, true);

    void* inst = protocol_keri.alloc();
    memcpy(protocol_keri.get_data(inst), data, sizeof(data));
    LFRFIDWriteRequest req = {.write_type = LFRFIDWriteTypeT5577};
    assert(protocol_keri.write_data(inst, &req));
    assert(req.t5577.blocks_to_write == 3);
    protocol_keri.free(inst);
    printf("  keri: OK\n");
}

static void test_nexwatch(void) {
    const uint8_t data[8] = {0x00, 0x12, 0x34, 0x56, 0x78, 0x80, 0xAB, 0xCD};
    test_protocol_roundtrip(&protocol_nexwatch, data, 96, 3, false, false);
    test_protocol_roundtrip(&protocol_nexwatch, data, 96, 3, true, false);
    test_protocol_roundtrip(&protocol_nexwatch, data, 96, 3, false, true);
    test_protocol_roundtrip(&protocol_nexwatch, data, 96, 3, true, true);

    void* inst = protocol_nexwatch.alloc();
    memcpy(protocol_nexwatch.get_data(inst), data, sizeof(data));
    LFRFIDWriteRequest req = {.write_type = LFRFIDWriteTypeT5577};
    assert(protocol_nexwatch.write_data(inst, &req));
    assert(req.t5577.blocks_to_write == 4);
    protocol_nexwatch.free(inst);
    printf("  nexwatch: OK\n");
}

int main(void) {
    printf("lfrfid_psk_codec host tests:\n");
    test_idteck();
    test_indala26();
    test_indala224();
    test_keri();
    test_nexwatch();
    printf("All lfrfid_psk_codec tests passed.\n");
    return 0;
}
