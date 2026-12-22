#include <furi.h>
#include <toolbox/protocols/protocol.h>
#include <bit_lib/bit_lib.h>
#include "lfrfid_protocols.h"
#include "../tools/psk_codec.h"

// Example: 4944544B 351FBE4B
// 01001001 01000100 01010100 01001011       00110101 00011111 10111110 01001011
// 4    9    4    4    5    4    4    B      3    5    1    F    B    E    4    B
// 0100 1001 0100 0100 0101 0100 0100 1011   0011 0101 0001 1111 1011 1110 0100 1011

#define IDTECK_PREAMBLE_BIT_SIZE  (32)
#define IDTECK_PREAMBLE_DATA_SIZE (8)

#define IDTECK_ENCODED_BIT_SIZE  (64)
#define IDTECK_ENCODED_DATA_SIZE (((IDTECK_ENCODED_BIT_SIZE) / 8) + IDTECK_PREAMBLE_DATA_SIZE)
#define IDTECK_ENCODED_DATA_LAST ((IDTECK_ENCODED_BIT_SIZE) / 8)

#define IDTECK_DECODED_BIT_SIZE  (64)
#define IDTECK_DECODED_DATA_SIZE (8)

#define IDTECK_US_PER_BIT             (255)
#define IDTECK_ENCODER_PULSES_PER_BIT (16)

typedef struct {
    uint8_t encoded_data[IDTECK_ENCODED_DATA_SIZE];
    uint8_t negative_encoded_data[IDTECK_ENCODED_DATA_SIZE];
    uint8_t corrupted_encoded_data[IDTECK_ENCODED_DATA_SIZE];
    uint8_t corrupted_negative_encoded_data[IDTECK_ENCODED_DATA_SIZE];

    uint8_t data[IDTECK_DECODED_DATA_SIZE];
    LfrfidPskEncoder encoder;
} ProtocolIdteck;

ProtocolIdteck* protocol_idteck_alloc(void) {
    ProtocolIdteck* protocol = malloc(sizeof(ProtocolIdteck));
    return protocol;
}

void protocol_idteck_free(ProtocolIdteck* protocol) {
    free(protocol);
}

uint8_t* protocol_idteck_get_data(ProtocolIdteck* protocol) {
    return protocol->data;
}

void protocol_idteck_decoder_start(ProtocolIdteck* protocol) {
    memset(protocol->encoded_data, 0, IDTECK_ENCODED_DATA_SIZE);
    memset(protocol->negative_encoded_data, 0, IDTECK_ENCODED_DATA_SIZE);
    memset(protocol->corrupted_encoded_data, 0, IDTECK_ENCODED_DATA_SIZE);
    memset(protocol->corrupted_negative_encoded_data, 0, IDTECK_ENCODED_DATA_SIZE);
}

static bool protocol_idteck_check_preamble(const uint8_t* data, size_t bit_index) {
    // Preamble 01001001 01000100 01010100 01001011
    if(*(const uint32_t*)&data[bit_index / 8] != 0b01001011010101000100010001001001) return false;
    return true;
}

static bool protocol_idteck_can_be_decoded(const uint8_t* data) {
    if(!protocol_idteck_check_preamble(data, 0)) return false;
    return true;
}

static void protocol_idteck_decoder_save(uint8_t* data_to, const uint8_t* data_from) {
    bit_lib_copy_bits(data_to, 0, 64, data_from, 0);
}

static const LfrfidPskDecoderConfig protocol_idteck_decoder_config = {
    .us_per_bit = IDTECK_US_PER_BIT,
    .encoded_bit_size = IDTECK_ENCODED_BIT_SIZE,
    .encoded_data_size = IDTECK_ENCODED_DATA_SIZE,
    .can_be_decoded = protocol_idteck_can_be_decoded,
    .save = protocol_idteck_decoder_save,
    .log_tag = "Idteck",
};

bool protocol_idteck_decoder_feed(ProtocolIdteck* protocol, bool level, uint32_t duration) {
    return lfrfid_psk_decoder_feed(
        &protocol_idteck_decoder_config,
        protocol->encoded_data,
        protocol->negative_encoded_data,
        protocol->corrupted_encoded_data,
        protocol->corrupted_negative_encoded_data,
        protocol->data,
        level,
        duration);
}

bool protocol_idteck_encoder_start(ProtocolIdteck* protocol) {
    memset(protocol->encoded_data, 0, IDTECK_ENCODED_DATA_SIZE);
    *(uint32_t*)&protocol->encoded_data[0] = 0b01001011010101000100010001001001;
    bit_lib_copy_bits(protocol->encoded_data, 32, 32, protocol->data, 32);

    lfrfid_psk_encoder_start(
        &protocol->encoder, protocol->encoded_data, IDTECK_ENCODED_BIT_SIZE, LfrfidPskMode1);

    return true;
}

LevelDuration protocol_idteck_encoder_yield(ProtocolIdteck* protocol) {
    return lfrfid_psk_encoder_yield(
        &protocol->encoder,
        protocol->encoded_data,
        IDTECK_ENCODED_BIT_SIZE,
        IDTECK_ENCODER_PULSES_PER_BIT,
        LfrfidPskMode1);
}

// factory code
static uint32_t get_fc(const uint8_t* data) {
    uint32_t fc = 0;
    fc = bit_lib_get_bits_32(data, 0, 32);
    return fc;
}

// card number
static uint32_t get_card(const uint8_t* data) {
    uint32_t cn = 0;
    cn = bit_lib_get_bits_32(data, 32, 32);
    return cn;
}

void protocol_idteck_render_data(ProtocolIdteck* protocol, FuriString* result) {
    const uint32_t fc = get_fc(protocol->data);
    const uint32_t card = get_card(protocol->data);

    furi_string_printf(
        result,
        "FC: %08lX\n"
        "Card: %08lX",
        fc,
        card);
}

bool protocol_idteck_write_data(ProtocolIdteck* protocol, void* data) {
    LFRFIDWriteRequest* request = (LFRFIDWriteRequest*)data;
    bool result = false;

    protocol_idteck_encoder_start(protocol);

    if(request->write_type == LFRFIDWriteTypeT5577) {
        request->t5577.block[0] = LFRFID_T5577_BITRATE_RF_32 | LFRFID_T5577_MODULATION_PSK1 |
                                  (2 << LFRFID_T5577_MAXBLOCK_SHIFT);
        request->t5577.block[1] = bit_lib_get_bits_32(protocol->encoded_data, 0, 32);
        request->t5577.block[2] = bit_lib_get_bits_32(protocol->encoded_data, 32, 32);
        request->t5577.blocks_to_write = 3;
        result = true;
    }
    return result;
}

const ProtocolBase protocol_idteck = {
    .name = "Idteck",
    .manufacturer = "IDTECK",
    .data_size = IDTECK_DECODED_DATA_SIZE,
    .features = LFRFIDFeaturePSK,
    .validate_count = 6,
    .alloc = (ProtocolAlloc)protocol_idteck_alloc,
    .free = (ProtocolFree)protocol_idteck_free,
    .get_data = (ProtocolGetData)protocol_idteck_get_data,
    .decoder =
        {
            .start = (ProtocolDecoderStart)protocol_idteck_decoder_start,
            .feed = (ProtocolDecoderFeed)protocol_idteck_decoder_feed,
        },
    .encoder =
        {
            .start = (ProtocolEncoderStart)protocol_idteck_encoder_start,
            .yield = (ProtocolEncoderYield)protocol_idteck_encoder_yield,
        },
    .render_data = (ProtocolRenderData)protocol_idteck_render_data,
    .render_brief_data = (ProtocolRenderData)protocol_idteck_render_data,
    .write_data = (ProtocolWriteData)protocol_idteck_write_data,
};
