/* Host regression test for ISO 14443-4 frame length checks and S(WTX) retry bounds. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <furi.h>
#include <nfc/helpers/iso14443_crc.h>
#include <nfc/helpers/iso14443_4_layer.h>
#include <nfc/protocols/iso14443_4a/iso14443_4a_poller_i.h>

#define TEST_MAX_ATTEMPTS (20U)

#define EXPECT_TRUE(cond)                                                            \
    do {                                                                             \
        if(!(cond)) {                                                                \
            fprintf(stderr, "FAIL %s:%d: expected %s\n", __FILE__, __LINE__, #cond); \
            exit(1);                                                                 \
        }                                                                            \
    } while(0)

#define EXPECT_EQ(a, b)                                 \
    do {                                                \
        long long _a = (long long)(a);                  \
        long long _b = (long long)(b);                  \
        if(_a != _b) {                                  \
            fprintf(                                    \
                stderr,                                 \
                "FAIL %s:%d: %s (%lld) != %s (%lld)\n", \
                __FILE__,                               \
                __LINE__,                               \
                #a,                                     \
                _a,                                     \
                #b,                                     \
                _b);                                    \
            exit(1);                                    \
        }                                               \
    } while(0)

/* ---- Minimal stubs for ISO 14443-3A / 4A dependencies linked by iso14443_4a_poller_i.c ---- */

void furi_delay_ms(uint32_t milliseconds) {
    (void)milliseconds;
}

Iso14443_3aError iso14443_3a_poller_halt(Iso14443_3aPoller* instance) {
    (void)instance;
    return Iso14443_3aErrorNone;
}

bool iso14443_4a_ats_parse(Iso14443_4aAtsData* data, const BitBuffer* buf) {
    (void)data;
    (void)buf;
    return false;
}

uint32_t iso14443_4a_get_fwt_fc_max(const Iso14443_4aData* data) {
    (void)data;
    return 4096U;
}

Iso14443_4aError iso14443_4a_process_error(Iso14443_3aError error) {
    switch(error) {
    case Iso14443_3aErrorNone:
        return Iso14443_4aErrorNone;
    case Iso14443_3aErrorNotPresent:
        return Iso14443_4aErrorNotPresent;
    case Iso14443_3aErrorTimeout:
        return Iso14443_4aErrorTimeout;
    default:
        return Iso14443_4aErrorProtocol;
    }
}

typedef enum {
    MockModeInfiniteSwtx,
    MockModeFiniteSwtxThenIBlock,
    MockModeShortSwtxWithStaleByte,
    MockModeCustomSingleResponse,
} MockMode;

static struct {
    MockMode mode;
    size_t exchanges;
    size_t swtx_count_before_reply;
    uint8_t custom_resp[16];
    size_t custom_resp_len;
} g_mock;

Iso14443_3aError iso14443_3a_poller_send_standard_frame(
    Iso14443_3aPoller* instance,
    const BitBuffer* tx_buffer,
    BitBuffer* rx_buffer,
    uint32_t fwt) {
    (void)instance;
    (void)tx_buffer;
    (void)fwt;

    g_mock.exchanges++;
    if(g_mock.exchanges > 100U) {
        fprintf(stderr, "FAIL: unbounded S(WTX) loop exceeded 100 exchanges\n");
        exit(1);
    }

    switch(g_mock.mode) {
    case MockModeInfiniteSwtx: {
        const uint8_t swtx[2] = {0xF2, 0x01};
        bit_buffer_copy_bytes(rx_buffer, swtx, sizeof(swtx));
        return Iso14443_3aErrorNone;
    }
    case MockModeFiniteSwtxThenIBlock: {
        if(g_mock.exchanges <= g_mock.swtx_count_before_reply) {
            const uint8_t swtx[2] = {0xF2, 0x02};
            bit_buffer_copy_bytes(rx_buffer, swtx, sizeof(swtx));
        } else {
            const uint8_t iblock[3] = {0x02, 0x90, 0x00};
            bit_buffer_copy_bytes(rx_buffer, iblock, sizeof(iblock));
        }
        return Iso14443_3aErrorNone;
    }
    case MockModeShortSwtxWithStaleByte: {
        /* Write 2 bytes then shrink logical size to 1 to detect stale-byte reads. */
        const uint8_t stale[2] = {0xF2, 0x01};
        bit_buffer_copy_bytes(rx_buffer, stale, sizeof(stale));
        bit_buffer_set_size_bytes(rx_buffer, 1);
        return Iso14443_3aErrorNone;
    }
    case MockModeCustomSingleResponse: {
        bit_buffer_copy_bytes(rx_buffer, g_mock.custom_resp, g_mock.custom_resp_len);
        return Iso14443_3aErrorNone;
    }
    }

    return Iso14443_3aErrorTimeout;
}

/* ---- Tests for iso14443_4_layer_decode_command ---- */

static void test_decode_command_empty_and_1byte_iblock(void) {
    Iso14443_4Layer* layer = iso14443_4_layer_alloc();
    BitBuffer* rx = bit_buffer_alloc(32);
    BitBuffer* out = bit_buffer_alloc(32);

    /* 0-byte frame must be skipped without reading byte 0 */
    bit_buffer_reset(rx);
    EXPECT_EQ(iso14443_4_layer_decode_command(layer, rx, out), Iso14443_4LayerResultSkip);

    /* CRC-valid 1-byte I-block (0x02 + 2-byte CRC, checked and trimmed to 1 byte) */
    const uint8_t pcb_only[1] = {0x02};
    const uint8_t stale[3] = {0xAA, 0xBB, 0xCC};
    bit_buffer_copy_bytes(out, stale, sizeof(stale));
    bit_buffer_copy_bytes(rx, pcb_only, sizeof(pcb_only));
    iso14443_crc_append(Iso14443CrcTypeA, rx);
    EXPECT_TRUE(iso14443_crc_check(Iso14443CrcTypeA, rx));
    iso14443_crc_trim(rx);
    EXPECT_EQ(bit_buffer_get_size_bytes(rx), 1);

    Iso14443_4LayerResult res = iso14443_4_layer_decode_command(layer, rx, out);
    EXPECT_TRUE(res == Iso14443_4LayerResultData || res == Iso14443_4LayerResultSkip);
    if(res == Iso14443_4LayerResultData) {
        EXPECT_EQ(bit_buffer_get_size_bytes(out), 0);
    }

    bit_buffer_free(out);
    bit_buffer_free(rx);
    iso14443_4_layer_free(layer);
}

static void test_decode_command_truncated_pps_and_valid_pps(void) {
    Iso14443_4Layer* layer = iso14443_4_layer_alloc();
    BitBuffer* rx = bit_buffer_alloc(32);
    BitBuffer* out = bit_buffer_alloc(32);

    /* Truncated 1-byte PPS (0xD0) with stale byte 1 */
    const uint8_t stale_pps1[3] = {0xD0, 0x11, 0x00};
    bit_buffer_copy_bytes(rx, stale_pps1, sizeof(stale_pps1));
    bit_buffer_set_size_bytes(rx, 1);
    EXPECT_EQ(iso14443_4_layer_decode_command(layer, rx, out), Iso14443_4LayerResultSkip);

    /* Truncated 2-byte PPS with PPS1 flag set (0xD0 0x11) and stale byte 2 */
    bit_buffer_copy_bytes(rx, stale_pps1, sizeof(stale_pps1));
    bit_buffer_set_size_bytes(rx, 2);
    EXPECT_EQ(iso14443_4_layer_decode_command(layer, rx, out), Iso14443_4LayerResultSkip);

    /* Valid 3-byte PPS (0xD0 0x11 0x00) must still succeed after truncated attempts */
    bit_buffer_copy_bytes(rx, stale_pps1, sizeof(stale_pps1));
    EXPECT_EQ(iso14443_4_layer_decode_command(layer, rx, out), Iso14443_4LayerResultSend);
    EXPECT_EQ(bit_buffer_get_size_bytes(out), 1);
    EXPECT_EQ(bit_buffer_get_byte(out, 0), 0xD0);

    /* Second PPS must be skipped (can_pps is now false) */
    const uint8_t valid_pps2[2] = {0xD0, 0x01};
    bit_buffer_copy_bytes(rx, valid_pps2, sizeof(valid_pps2));
    EXPECT_EQ(iso14443_4_layer_decode_command(layer, rx, out), Iso14443_4LayerResultSkip);

    bit_buffer_free(out);
    bit_buffer_free(rx);
    iso14443_4_layer_free(layer);
}

static void test_decode_command_truncated_cid_nad_and_valid_frames(void) {
    Iso14443_4Layer* layer = iso14443_4_layer_alloc();
    BitBuffer* rx = bit_buffer_alloc(32);
    BitBuffer* out = bit_buffer_alloc(32);

    iso14443_4_layer_set_cid(layer, 0);
    iso14443_4_layer_set_nad_supported(layer, true);

    /* Truncated I-block with CID bit set (0x0A, 1 byte) */
    const uint8_t iblock_cid_stale[3] = {0x0A, 0x00, 0x55};
    bit_buffer_copy_bytes(rx, iblock_cid_stale, sizeof(iblock_cid_stale));
    bit_buffer_set_size_bytes(rx, 1);
    EXPECT_EQ(iso14443_4_layer_decode_command(layer, rx, out), Iso14443_4LayerResultSkip);

    /* Empty-INF I-block with CID (0x0A 0x00, 2 bytes) must not crash */
    bit_buffer_copy_bytes(rx, iblock_cid_stale, sizeof(iblock_cid_stale));
    bit_buffer_set_size_bytes(rx, 2);
    Iso14443_4LayerResult res = iso14443_4_layer_decode_command(layer, rx, out);
    EXPECT_TRUE(res == Iso14443_4LayerResultData || res == Iso14443_4LayerResultSkip);
    if(res == Iso14443_4LayerResultData) {
        EXPECT_EQ(bit_buffer_get_size_bytes(out), 0);
    }

    /* Truncated I-block with CID+NAD (0x0E 0x00, 2 bytes) missing NAD byte */
    const uint8_t iblock_cid_nad_stale[4] = {0x0E, 0x00, 0x00, 0x99};
    bit_buffer_copy_bytes(rx, iblock_cid_nad_stale, sizeof(iblock_cid_nad_stale));
    bit_buffer_set_size_bytes(rx, 2);
    EXPECT_EQ(iso14443_4_layer_decode_command(layer, rx, out), Iso14443_4LayerResultSkip);

    /* Empty-INF I-block with CID+NAD (0x0E 0x00 0x00, 3 bytes) must not crash */
    bit_buffer_copy_bytes(rx, iblock_cid_nad_stale, sizeof(iblock_cid_nad_stale));
    bit_buffer_set_size_bytes(rx, 3);
    res = iso14443_4_layer_decode_command(layer, rx, out);
    EXPECT_TRUE(res == Iso14443_4LayerResultData || res == Iso14443_4LayerResultSkip);
    if(res == Iso14443_4LayerResultData) {
        EXPECT_EQ(bit_buffer_get_size_bytes(out), 0);
    }

    /* Valid I-block with CID+NAD+payload */
    const uint8_t iblock_full[5] = {0x0E, 0x00, 0x42, 0xDE, 0xAD};
    bit_buffer_copy_bytes(rx, iblock_full, sizeof(iblock_full));
    EXPECT_EQ(iso14443_4_layer_decode_command(layer, rx, out), Iso14443_4LayerResultData);
    EXPECT_EQ(bit_buffer_get_size_bytes(out), 2);
    EXPECT_EQ(bit_buffer_get_byte(out, 0), 0xDE);
    EXPECT_EQ(bit_buffer_get_byte(out, 1), 0xAD);

    /* Truncated S-block with CID bit set (0xCA, 1 byte) */
    const uint8_t sblock_cid_stale[2] = {0xCA, 0x00};
    bit_buffer_copy_bytes(rx, sblock_cid_stale, sizeof(sblock_cid_stale));
    bit_buffer_set_size_bytes(rx, 1);
    EXPECT_EQ(iso14443_4_layer_decode_command(layer, rx, out), Iso14443_4LayerResultSkip);

    /* Valid DESELECT S-block with CID (0xCA 0x00) */
    bit_buffer_copy_bytes(rx, sblock_cid_stale, sizeof(sblock_cid_stale));
    EXPECT_EQ(
        iso14443_4_layer_decode_command(layer, rx, out),
        Iso14443_4LayerResultSend | Iso14443_4LayerResultHalt);

    bit_buffer_free(out);
    bit_buffer_free(rx);
    iso14443_4_layer_free(layer);
}

/* ---- Tests for iso14443_4_layer_decode_response_pwt_ext ---- */

static void test_decode_response_pwt_ext(void) {
    Iso14443_4Layer* layer = iso14443_4_layer_alloc();
    BitBuffer* tx_in = bit_buffer_alloc(32);
    BitBuffer* tx_block = bit_buffer_alloc(32);
    BitBuffer* rx = bit_buffer_alloc(32);
    BitBuffer* out = bit_buffer_alloc(32);

    const uint8_t apdu[4] = {0x00, 0xA4, 0x04, 0x00};
    bit_buffer_copy_bytes(tx_in, apdu, sizeof(apdu));
    iso14443_4_layer_encode_command(layer, tx_in, tx_block);
    /* pcb_prev is now 0x02 */

    /* 0-byte response -> protocol error */
    bit_buffer_reset(rx);
    EXPECT_EQ(iso14443_4_layer_decode_response_pwt_ext(layer, out, rx), Iso14443_4aErrorProtocol);

    /* 1-byte matching I-block (0x02) must not SIGABRT in bit_buffer_copy_right */
    const uint8_t pcb_only[1] = {0x02};
    bit_buffer_copy_bytes(rx, pcb_only, sizeof(pcb_only));
    EXPECT_EQ(iso14443_4_layer_decode_response_pwt_ext(layer, out, rx), Iso14443_4aErrorNone);
    EXPECT_EQ(bit_buffer_get_size_bytes(out), 0);

    /* 1-byte S(WTX) (0xF2) with stale byte 1 -> protocol error */
    const uint8_t swtx_stale[2] = {0xF2, 0x05};
    bit_buffer_copy_bytes(rx, swtx_stale, sizeof(swtx_stale));
    bit_buffer_set_size_bytes(rx, 1);
    EXPECT_EQ(iso14443_4_layer_decode_response_pwt_ext(layer, out, rx), Iso14443_4aErrorProtocol);

    /* Valid 2-byte S(WTX) (0xF2 0x05) -> Iso14443_4aErrorSendExtra with {0xF2, 0x05} */
    bit_buffer_copy_bytes(rx, swtx_stale, sizeof(swtx_stale));
    EXPECT_EQ(iso14443_4_layer_decode_response_pwt_ext(layer, out, rx), Iso14443_4aErrorSendExtra);
    EXPECT_EQ(bit_buffer_get_size_bytes(out), 2);
    EXPECT_EQ(bit_buffer_get_byte(out, 0), 0xF2);
    EXPECT_EQ(bit_buffer_get_byte(out, 1), 0x05);

    /* Valid I-block with payload */
    const uint8_t valid_iblock[3] = {0x02, 0x90, 0x00};
    bit_buffer_copy_bytes(rx, valid_iblock, sizeof(valid_iblock));
    EXPECT_EQ(iso14443_4_layer_decode_response_pwt_ext(layer, out, rx), Iso14443_4aErrorNone);
    EXPECT_EQ(bit_buffer_get_size_bytes(out), 2);
    EXPECT_EQ(bit_buffer_get_byte(out, 0), 0x90);
    EXPECT_EQ(bit_buffer_get_byte(out, 1), 0x00);

    bit_buffer_free(out);
    bit_buffer_free(rx);
    bit_buffer_free(tx_block);
    bit_buffer_free(tx_in);
    iso14443_4_layer_free(layer);
}

/* ---- Tests for iso14443_4_layer_decode_response ---- */

static void test_decode_response_empty_and_short(void) {
    Iso14443_4Layer* layer = iso14443_4_layer_alloc();
    BitBuffer* tx_in = bit_buffer_alloc(32);
    BitBuffer* tx_block = bit_buffer_alloc(32);
    BitBuffer* rx = bit_buffer_alloc(32);
    BitBuffer* out = bit_buffer_alloc(32);

    const uint8_t payload[2] = {0x01, 0x02};
    bit_buffer_copy_bytes(tx_in, payload, sizeof(payload));

    /* 0-byte response for I-block, R-block, chaining I-block, and S-block */
    iso14443_4_layer_encode_command(layer, tx_in, tx_block);
    bit_buffer_reset(rx);
    EXPECT_TRUE(!iso14443_4_layer_decode_response(layer, out, rx));

    iso14443_4_layer_reset(layer);
    iso14443_4_layer_set_r_block(layer, true, false);
    bit_buffer_reset(tx_block);
    iso14443_4_layer_encode_command(layer, tx_in, tx_block);
    /* Write stale R-block byte 0 then set size to 0 to confirm length check runs first */
    const uint8_t stale_r[1] = {0xA2};
    bit_buffer_copy_bytes(rx, stale_r, sizeof(stale_r));
    bit_buffer_set_size_bytes(rx, 0);
    EXPECT_TRUE(!iso14443_4_layer_decode_response(layer, out, rx));

    iso14443_4_layer_reset(layer);
    iso14443_4_layer_set_i_block(layer, true, false);
    bit_buffer_reset(tx_block);
    iso14443_4_layer_encode_command(layer, tx_in, tx_block);
    bit_buffer_copy_bytes(rx, stale_r, sizeof(stale_r));
    bit_buffer_set_size_bytes(rx, 0);
    EXPECT_TRUE(!iso14443_4_layer_decode_response(layer, out, rx));

    /* 1-byte I-block response clears stale output_data and succeeds */
    iso14443_4_layer_reset(layer);
    bit_buffer_reset(tx_block);
    iso14443_4_layer_encode_command(layer, tx_in, tx_block);
    bit_buffer_copy_bytes(out, payload, sizeof(payload));
    const uint8_t pcb_only[1] = {0x02};
    bit_buffer_copy_bytes(rx, pcb_only, sizeof(pcb_only));
    EXPECT_TRUE(iso14443_4_layer_decode_response(layer, out, rx));
    EXPECT_EQ(bit_buffer_get_size_bytes(out), 0);

    bit_buffer_free(out);
    bit_buffer_free(rx);
    bit_buffer_free(tx_block);
    bit_buffer_free(tx_in);
    iso14443_4_layer_free(layer);
}

/* ---- Tests for iso14443_4a_poller_send_block ---- */

static void setup_poller(Iso14443_4aPoller* poller) {
    memset(poller, 0, sizeof(*poller));
    poller->iso14443_4_layer = iso14443_4_layer_alloc();
    poller->tx_buffer = bit_buffer_alloc(64);
    poller->rx_buffer = bit_buffer_alloc(64);
}

static void teardown_poller(Iso14443_4aPoller* poller) {
    iso14443_4_layer_free(poller->iso14443_4_layer);
    bit_buffer_free(poller->tx_buffer);
    bit_buffer_free(poller->rx_buffer);
}

static void test_poller_send_block_swtx_bounds(void) {
    Iso14443_4aPoller poller;
    BitBuffer* tx_in = bit_buffer_alloc(32);
    BitBuffer* rx_out = bit_buffer_alloc(32);
    const uint8_t apdu[4] = {0x00, 0xA4, 0x04, 0x00};
    bit_buffer_copy_bytes(tx_in, apdu, sizeof(apdu));

    /* 1. Infinite S(WTX) loop must terminate within ISO14443_4A_SEND_BLOCK_MAX_ATTEMPTS */
    setup_poller(&poller);
    memset(&g_mock, 0, sizeof(g_mock));
    g_mock.mode = MockModeInfiniteSwtx;
    Iso14443_4aError err = iso14443_4a_poller_send_block(&poller, tx_in, rx_out);
    EXPECT_EQ(err, Iso14443_4aErrorProtocol);
    EXPECT_TRUE(g_mock.exchanges <= TEST_MAX_ATTEMPTS);
    teardown_poller(&poller);

    /* 2. 1-byte S(WTX) (0xF2) with stale byte 1 -> immediate protocol error */
    setup_poller(&poller);
    memset(&g_mock, 0, sizeof(g_mock));
    g_mock.mode = MockModeShortSwtxWithStaleByte;
    err = iso14443_4a_poller_send_block(&poller, tx_in, rx_out);
    EXPECT_EQ(err, Iso14443_4aErrorProtocol);
    EXPECT_EQ(g_mock.exchanges, 1);
    teardown_poller(&poller);

    /* 3. S(WTX) with wtxm == 0 (0xF2 0x00) -> protocol error */
    setup_poller(&poller);
    memset(&g_mock, 0, sizeof(g_mock));
    g_mock.mode = MockModeCustomSingleResponse;
    g_mock.custom_resp[0] = 0xF2;
    g_mock.custom_resp[1] = 0x00;
    g_mock.custom_resp_len = 2;
    err = iso14443_4a_poller_send_block(&poller, tx_in, rx_out);
    EXPECT_EQ(err, Iso14443_4aErrorProtocol);
    EXPECT_EQ(g_mock.exchanges, 1);
    teardown_poller(&poller);

    /* 4. S(WTX) with wtxm > 0x3B (0xF2 0x3C) -> protocol error */
    setup_poller(&poller);
    memset(&g_mock, 0, sizeof(g_mock));
    g_mock.mode = MockModeCustomSingleResponse;
    g_mock.custom_resp[0] = 0xF2;
    g_mock.custom_resp[1] = 0x3C;
    g_mock.custom_resp_len = 2;
    err = iso14443_4a_poller_send_block(&poller, tx_in, rx_out);
    EXPECT_EQ(err, Iso14443_4aErrorProtocol);
    EXPECT_EQ(g_mock.exchanges, 1);
    teardown_poller(&poller);

    /* 5. Legitimate finite S(WTX) sequence followed by valid I-block succeeds */
    setup_poller(&poller);
    memset(&g_mock, 0, sizeof(g_mock));
    g_mock.mode = MockModeFiniteSwtxThenIBlock;
    g_mock.swtx_count_before_reply = 5;
    err = iso14443_4a_poller_send_block(&poller, tx_in, rx_out);
    EXPECT_EQ(err, Iso14443_4aErrorNone);
    EXPECT_EQ(g_mock.exchanges, 6);
    EXPECT_EQ(bit_buffer_get_size_bytes(rx_out), 2);
    EXPECT_EQ(bit_buffer_get_byte(rx_out, 0), 0x90);
    EXPECT_EQ(bit_buffer_get_byte(rx_out, 1), 0x00);
    teardown_poller(&poller);

    bit_buffer_free(rx_out);
    bit_buffer_free(tx_in);
}

int main(void) {
    test_decode_command_empty_and_1byte_iblock();
    test_decode_command_truncated_pps_and_valid_pps();
    test_decode_command_truncated_cid_nad_and_valid_frames();
    test_decode_response_pwt_ext();
    test_decode_response_empty_and_short();
    test_poller_send_block_swtx_bounds();
    printf("nfc_iso14443_4_layer: all tests passed\n");
    return 0;
}
