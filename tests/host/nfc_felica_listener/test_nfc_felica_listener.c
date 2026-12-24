/* Host regression test for FeliCa listener frame length validation and protocol handling. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <furi.h>
#include <nfc/nfc.h>
#include <nfc/helpers/felica_crc.h>
#include <nfc/protocols/nfc_listener_base.h>
#include <nfc/protocols/felica/felica.h>
#include <nfc/protocols/felica/felica_listener.h>
#include <nfc/protocols/felica/felica_listener_i.h>

extern const NfcListenerBase nfc_listener_felica;

/* ---- Mock NFC transport & crypto stubs ---- */

struct Nfc {
    size_t tx_calls;
    size_t anticol_calls;
    uint8_t last_tx[256];
    size_t last_tx_len;
    NfcError next_tx_err;
};

void nfc_set_fdt_listen_fc(Nfc* instance, uint32_t fdt_listen_fc) {
    (void)instance;
    (void)fdt_listen_fc;
}

void nfc_config(Nfc* instance, NfcMode mode, NfcTech tech) {
    (void)instance;
    (void)mode;
    (void)tech;
}

NfcError nfc_felica_listener_set_sensf_res_data(
    Nfc* instance,
    const uint8_t* idm,
    const uint8_t idm_len,
    const uint8_t* pmm,
    const uint8_t pmm_len,
    const uint16_t sys_code) {
    (void)instance;
    (void)idm;
    (void)idm_len;
    (void)pmm;
    (void)pmm_len;
    (void)sys_code;
    return NfcErrorNone;
}

void nfc_felica_listener_timer_anticol_start(Nfc* instance, uint8_t target_time_slot) {
    (void)target_time_slot;
    instance->anticol_calls++;
}

NfcError nfc_listener_tx(Nfc* instance, const BitBuffer* tx_buffer) {
    instance->tx_calls++;
    const size_t len = bit_buffer_get_size_bytes(tx_buffer);
    instance->last_tx_len = len < sizeof(instance->last_tx) ? len : sizeof(instance->last_tx);
    memcpy(instance->last_tx, bit_buffer_get_data(tx_buffer), instance->last_tx_len);
    return instance->next_tx_err;
}

void felica_calculate_session_key(
    mbedtls_des3_context* ctx,
    const uint8_t* ck,
    const uint8_t* rc,
    uint8_t* out) {
    (void)ctx;
    (void)ck;
    (void)rc;
    memset(out, 0, FELICA_DATA_BLOCK_SIZE);
}

void felica_calculate_mac_read(
    mbedtls_des3_context* ctx,
    const uint8_t* session_key,
    const uint8_t* rc,
    const uint8_t* blocks,
    const uint8_t block_count,
    const uint8_t* data,
    uint8_t* mac) {
    (void)ctx;
    (void)session_key;
    (void)rc;
    (void)blocks;
    (void)block_count;
    (void)data;
    memset(mac, 0, 8);
}

void felica_calculate_mac_write(
    mbedtls_des3_context* ctx,
    const uint8_t* session_key,
    const uint8_t* rc,
    const uint8_t* wcnt,
    const uint8_t* data,
    uint8_t* mac) {
    (void)ctx;
    (void)session_key;
    (void)rc;
    (void)wcnt;
    (void)data;
    memset(mac, 0, 8);
}

/* ---- Helpers ---- */

static int failures = 0;

#define CHECK(cond, msg)                                                      \
    do {                                                                      \
        if(!(cond)) {                                                         \
            fprintf(stderr, "FAIL (%s:%d): %s\n", __FILE__, __LINE__, (msg)); \
            failures++;                                                       \
        }                                                                     \
    } while(0)

typedef struct {
    Nfc nfc;
    FelicaData data;
    FelicaListener* listener;
    BitBuffer* rx_buf;
} TestHarness;

static void harness_init(TestHarness* h, size_t rx_capacity) {
    memset(h, 0, sizeof(*h));
    for(size_t i = 0; i < sizeof(h->data.idm.data); i++) {
        h->data.idm.data[i] = (uint8_t)(i + 1);
    }
    for(size_t i = 0; i < sizeof(h->data.pmm.data); i++) {
        h->data.pmm.data[i] = (uint8_t)(0xA0 + i);
    }
    /* Allow read/write on SPAD blocks 0..13 and REG, MC[2]=0xFF (RW system blocks) */
    h->data.data.fs.mc.data[0] = 0xFF;
    h->data.data.fs.mc.data[1] = 0xFF;
    h->data.data.fs.mc.data[FELICA_MC_ALL_BYTE] = 0xFF;
    h->data.data.fs.mc.data[FELICA_MC_SYS_OP] = 0x01;
    h->data.data.fs.sys_c.data[0] = 0x88;
    h->data.data.fs.sys_c.data[1] = 0xB4;

    for(size_t i = 0; i < FELICA_DATA_BLOCK_SIZE; i++) {
        h->data.data.fs.spad[0].data[i] = (uint8_t)(0x10 + i);
        h->data.data.fs.spad[1].data[i] = (uint8_t)(0x20 + i);
    }

    h->listener = nfc_listener_felica.alloc(&h->nfc, &h->data);
    h->rx_buf = bit_buffer_alloc(rx_capacity);
}

static void harness_deinit(TestHarness* h) {
    nfc_listener_felica.free(h->listener);
    bit_buffer_free(h->rx_buf);
}

static NfcCommand harness_send_frame(TestHarness* h, const uint8_t* frame, size_t len) {
    bit_buffer_reset(h->rx_buf);
    bit_buffer_copy_bytes(h->rx_buf, frame, len);
    felica_crc_append(h->rx_buf);

    NfcEvent nfc_event = {
        .type = NfcEventTypeRxEnd,
        .data.buffer = h->rx_buf,
    };
    NfcGenericEvent generic_event = {
        .protocol = NfcProtocolInvalid,
        .instance = &h->nfc,
        .event_data = &nfc_event,
    };
    return nfc_listener_felica.run(generic_event, h->listener);
}

/* ---- Polling tests ---- */

static void test_polling_valid_and_invalid_lengths(void) {
    TestHarness h;
    harness_init(&h, 256);

    /* Valid 6-byte Polling with Lite-S system code (0x88B4) and request_code=0x01 */
    static const uint8_t poll_lites[6] = {0x06, 0x00, 0x88, 0xB4, 0x01, 0x00};
    NfcCommand cmd = harness_send_frame(&h, poll_lites, sizeof(poll_lites));
    CHECK(cmd == NfcCommandContinue, "valid 6-byte Lite-S polling returns NfcCommandContinue");
    CHECK(h.nfc.tx_calls == 1, "valid 6-byte Lite-S polling transmits response");
    CHECK(h.nfc.last_tx_len == 20 + FELICA_CRC_SIZE, "Lite-S polling response is 20B + CRC");
    CHECK(h.nfc.last_tx[0] == 20 && h.nfc.last_tx[1] == 0x01, "polling response header matches");
    CHECK(
        memcmp(&h.nfc.last_tx[2], h.data.idm.data, FELICA_IDM_SIZE) == 0,
        "polling response IDm matches");
    CHECK(
        memcmp(&h.nfc.last_tx[10], h.data.pmm.data, FELICA_PMM_SIZE) == 0,
        "polling response PMm matches");
    CHECK(
        h.nfc.last_tx[18] == 0x88 && h.nfc.last_tx[19] == 0xB4,
        "polling response optional system code matches");

    /* Valid 6-byte Polling with request_code=0x00 (18-byte response) */
    h.nfc.tx_calls = 0;
    static const uint8_t poll_no_req[6] = {0x06, 0x00, 0x88, 0xB4, 0x00, 0x00};
    cmd = harness_send_frame(&h, poll_no_req, sizeof(poll_no_req));
    CHECK(cmd == NfcCommandContinue, "valid 6-byte polling without request data succeeds");
    CHECK(h.nfc.tx_calls == 1, "polling without request data transmits response");
    CHECK(h.nfc.last_tx_len == 18 + FELICA_CRC_SIZE, "polling response without req data is 18B");

    /* Valid 6-byte Polling with unsupported system code -> NfcCommandReset */
    h.nfc.tx_calls = 0;
    static const uint8_t poll_unsupported[6] = {0x06, 0x00, 0x12, 0x34, 0x00, 0x00};
    cmd = harness_send_frame(&h, poll_unsupported, sizeof(poll_unsupported));
    CHECK(cmd == NfcCommandReset, "unsupported system code returns NfcCommandReset");
    CHECK(h.nfc.tx_calls == 0, "unsupported system code does not transmit");

    /* Truncated 5-byte Polling frame rejected */
    h.nfc.tx_calls = 0;
    static const uint8_t poll_5[5] = {0x05, 0x00, 0x88, 0xB4, 0x01};
    cmd = harness_send_frame(&h, poll_5, sizeof(poll_5));
    CHECK(cmd == NfcCommandContinue, "5-byte polling returns NfcCommandContinue");
    CHECK(h.nfc.tx_calls == 0, "5-byte polling rejected (tx_calls == 0)");
    CHECK(h.listener->request_size_buf == 0, "5-byte polling leaves request_size_buf == 0");
    CHECK(h.listener->block_list_size == 0, "5-byte polling leaves block_list_size == 0");

    /* Overlong 7-byte Polling frame rejected */
    static const uint8_t poll_7[7] = {0x07, 0x00, 0x88, 0xB4, 0x01, 0x00, 0x00};
    cmd = harness_send_frame(&h, poll_7, sizeof(poll_7));
    CHECK(cmd == NfcCommandContinue, "7-byte polling returns NfcCommandContinue");
    CHECK(h.nfc.tx_calls == 0, "7-byte polling rejected (tx_calls == 0)");
    CHECK(h.listener->request_size_buf == 0, "7-byte polling leaves request_size_buf == 0");
    CHECK(h.listener->block_list_size == 0, "7-byte polling leaves block_list_size == 0");

    harness_deinit(&h);
}

/* ---- Valid Read & Write tests ---- */

static void test_valid_read_and_write_frames(void) {
    TestHarness h;
    harness_init(&h, 256);

    /* Valid 1-block Read Without Encryption (14B header + 2B block list element = 16B) */
    static const uint8_t valid_read[16] = {
        0x10, /* length */
        0x06, /* cmd: Read Without Encryption */
        0x01,
        0x02,
        0x03,
        0x04,
        0x05,
        0x06,
        0x07,
        0x08, /* IDm */
        0x01, /* service_num */
        0x0B,
        0x00, /* service_code: RO access (0x000B LE) */
        0x01, /* block_count */
        0x80,
        0x00, /* 2-byte block list element: len=1, block 0x00 (SPAD0) */
    };
    NfcCommand cmd = harness_send_frame(&h, valid_read, sizeof(valid_read));
    CHECK(cmd == NfcCommandContinue, "valid Read returns NfcCommandContinue");
    CHECK(h.nfc.tx_calls == 1, "valid Read transmits response");
    CHECK(h.nfc.last_tx_len == 29 + FELICA_CRC_SIZE, "valid 1-block Read response is 29B + CRC");
    CHECK(
        h.nfc.last_tx[1] == 0x07 && h.nfc.last_tx[10] == 0x00 && h.nfc.last_tx[11] == 0x00 &&
            h.nfc.last_tx[12] == 0x01,
        "valid Read response header and status flags match");
    CHECK(
        memcmp(&h.nfc.last_tx[13], h.data.data.fs.spad[0].data, FELICA_DATA_BLOCK_SIZE) == 0,
        "valid Read returns SPAD0 contents");

    /* Valid 1-block Write Without Encryption (14B header + 2B block list + 16B data = 32B) */
    h.nfc.tx_calls = 0;
    uint8_t valid_write[32] = {
        0x20, /* length */
        0x08, /* cmd: Write Without Encryption */
        0x01,
        0x02,
        0x03,
        0x04,
        0x05,
        0x06,
        0x07,
        0x08, /* IDm */
        0x01, /* service_num */
        0x09,
        0x00, /* service_code: RW access (0x0009 LE) */
        0x01, /* block_count */
        0x80,
        0x00, /* 2-byte block list element: len=1, block 0x00 (SPAD0) */
    };
    for(size_t i = 0; i < FELICA_DATA_BLOCK_SIZE; i++) {
        valid_write[16 + i] = (uint8_t)(0x50 + i);
    }
    cmd = harness_send_frame(&h, valid_write, sizeof(valid_write));
    CHECK(cmd == NfcCommandContinue, "valid Write returns NfcCommandContinue");
    CHECK(h.nfc.tx_calls == 1, "valid Write transmits response");
    CHECK(h.nfc.last_tx_len == 12 + FELICA_CRC_SIZE, "valid Write response is 12B + CRC");
    CHECK(
        h.nfc.last_tx[1] == 0x09 && h.nfc.last_tx[10] == 0x00 && h.nfc.last_tx[11] == 0x00,
        "valid Write response status flags are 0x00/0x00");
    CHECK(
        memcmp(h.data.data.fs.spad[0].data, &valid_write[16], FELICA_DATA_BLOCK_SIZE) == 0,
        "valid Write updates SPAD0");
    CHECK(h.data.data.fs.wcnt.data[0] == 1, "valid Write increments WCNT");

    harness_deinit(&h);
}

/* ---- Truncated frame regression tests ---- */

static void test_truncated_frames_rejected(void) {
    TestHarness h;
    harness_init(&h, 256);

    uint8_t expected_spad0[FELICA_DATA_BLOCK_SIZE];
    memcpy(expected_spad0, h.data.data.fs.spad[0].data, FELICA_DATA_BLOCK_SIZE);

    /* 1-byte frame */
    static const uint8_t frame_1[1] = {0x01};
    harness_send_frame(&h, frame_1, sizeof(frame_1));
    CHECK(h.nfc.tx_calls == 0, "1-byte frame produces tx_calls == 0");
    CHECK(h.listener->request_size_buf == 0, "1-byte frame leaves request_size_buf == 0");
    CHECK(h.listener->block_list_size == 0, "1-byte frame leaves block_list_size == 0");

    /* 2-byte frame */
    static const uint8_t frame_2[2] = {0x02, 0x06};
    harness_send_frame(&h, frame_2, sizeof(frame_2));
    CHECK(h.nfc.tx_calls == 0, "2-byte frame produces tx_calls == 0");
    CHECK(h.listener->request_size_buf == 0, "2-byte frame leaves request_size_buf == 0");
    CHECK(h.listener->block_list_size == 0, "2-byte frame leaves block_list_size == 0");

    /* 6-byte non-Polling frame */
    static const uint8_t frame_6[6] = {0x06, 0x06, 0x01, 0x02, 0x03, 0x04};
    harness_send_frame(&h, frame_6, sizeof(frame_6));
    CHECK(h.nfc.tx_calls == 0, "6-byte Read frame produces tx_calls == 0");
    CHECK(h.listener->request_size_buf == 0, "6-byte Read frame leaves request_size_buf == 0");
    CHECK(h.listener->block_list_size == 0, "6-byte Read frame leaves block_list_size == 0");

    /* 10-byte Read frame (key proof check) */
    static const uint8_t short_read[10] = {
        0x0A, 0x06, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08};
    harness_send_frame(&h, short_read, sizeof(short_read));
    CHECK(h.nfc.tx_calls == 0, "10-byte Read frame produces tx_calls == 0");
    CHECK(h.listener->request_size_buf == 0, "10-byte Read frame leaves request_size_buf == 0");
    CHECK(h.listener->block_list_size == 0, "10-byte Read frame leaves block_list_size == 0");

    /* 10-byte Write frame */
    static const uint8_t short_write_10[10] = {
        0x0A, 0x08, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08};
    harness_send_frame(&h, short_write_10, sizeof(short_write_10));
    CHECK(h.nfc.tx_calls == 0, "10-byte Write frame produces tx_calls == 0");
    CHECK(h.listener->request_size_buf == 0, "10-byte Write frame leaves request_size_buf == 0");
    CHECK(h.listener->block_list_size == 0, "10-byte Write frame leaves block_list_size == 0");

    /* 13-byte Read frame */
    static const uint8_t short_read_13[13] = {
        0x0D, 0x06, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x01, 0x0B, 0x00};
    harness_send_frame(&h, short_read_13, sizeof(short_read_13));
    CHECK(h.nfc.tx_calls == 0, "13-byte Read frame produces tx_calls == 0");
    CHECK(h.listener->request_size_buf == 0, "13-byte Read frame leaves request_size_buf == 0");
    CHECK(h.listener->block_list_size == 0, "13-byte Read frame leaves block_list_size == 0");

    /* 13-byte Write frame (previously overwrote SPAD0 with OOB bytes) */
    static const uint8_t short_write_13[13] = {
        0x0D, 0x08, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x01, 0x09, 0x00};
    harness_send_frame(&h, short_write_13, sizeof(short_write_13));
    CHECK(h.nfc.tx_calls == 0, "13-byte Write frame produces tx_calls == 0");
    CHECK(h.listener->request_size_buf == 0, "13-byte Write frame leaves request_size_buf == 0");
    CHECK(h.listener->block_list_size == 0, "13-byte Write frame leaves block_list_size == 0");

    /* 14-byte Read frame (header only, no block list) */
    static const uint8_t header_only_read[14] = {
        0x0E, 0x06, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x01, 0x0B, 0x00, 0x01};
    harness_send_frame(&h, header_only_read, sizeof(header_only_read));
    CHECK(h.nfc.tx_calls == 0, "14-byte header-only Read frame produces tx_calls == 0");
    CHECK(h.listener->request_size_buf == 0, "14-byte Read frame leaves request_size_buf == 0");
    CHECK(h.listener->block_list_size == 0, "14-byte Read frame leaves block_list_size == 0");

    /* 31-byte Write frame (1 byte short of 16-byte block data) */
    uint8_t short_write_data[31];
    memset(short_write_data, 0xAA, sizeof(short_write_data));
    short_write_data[0] = sizeof(short_write_data);
    short_write_data[1] = 0x08;
    for(size_t i = 0; i < FELICA_IDM_SIZE; i++) {
        short_write_data[2 + i] = (uint8_t)(i + 1);
    }
    short_write_data[10] = 0x01;
    short_write_data[11] = 0x09;
    short_write_data[12] = 0x00;
    short_write_data[13] = 0x01;
    short_write_data[14] = 0x80;
    short_write_data[15] = 0x00;
    harness_send_frame(&h, short_write_data, sizeof(short_write_data));
    CHECK(h.nfc.tx_calls == 0, "31-byte Write frame (short data) produces tx_calls == 0");

    CHECK(
        memcmp(h.data.data.fs.spad[0].data, expected_spad0, FELICA_DATA_BLOCK_SIZE) == 0,
        "SPAD0 remains unchanged after all truncated frames");

    harness_deinit(&h);
}

/* ---- 256-byte RX buffer & overflow boundary tests ---- */

static void test_max_rx_buffer_and_overflow(void) {
    TestHarness h;
    harness_init(&h, 260);

    /* 256-byte RX buffer (254-byte payload + 2-byte CRC): must not overflow uint8_t */
    uint8_t max_frame[254];
    memset(max_frame, 0x80, sizeof(max_frame));
    max_frame[0] = sizeof(max_frame);
    max_frame[1] = 0x06; /* Read Without Encryption */
    for(size_t i = 0; i < FELICA_IDM_SIZE; i++) {
        max_frame[2 + i] = (uint8_t)(i + 1);
    }
    max_frame[10] = 0x01; /* service_num */
    max_frame[11] = 0x0B;
    max_frame[12] = 0x00; /* service_code RO */
    max_frame[13] = 0x01; /* block_count = 1 */
    max_frame[14] = 0x80;
    max_frame[15] = 0x00; /* block 0 (SPAD0) */

    harness_send_frame(&h, max_frame, sizeof(max_frame));
    CHECK(h.nfc.tx_calls == 1, "254-byte payload (256-byte RX buffer) Read succeeds");
    CHECK(
        h.nfc.last_tx_len == 29 + FELICA_CRC_SIZE && h.nfc.last_tx[10] == 0x00 &&
            h.nfc.last_tx[11] == 0x00,
        "254-byte payload Read produces valid response");

    /* 258-byte RX buffer (256-byte payload + 2-byte CRC): exceeds uint8_t length -> rejected */
    h.nfc.tx_calls = 0;
    uint8_t oversize_frame[256];
    memset(oversize_frame, 0, sizeof(oversize_frame));
    oversize_frame[0] = 0x00; /* would match (uint8_t)256 if truncated */
    oversize_frame[1] = 0x06;
    harness_send_frame(&h, oversize_frame, sizeof(oversize_frame));
    CHECK(h.nfc.tx_calls == 0, "256-byte payload (258-byte RX buffer) is rejected");
    CHECK(h.listener->request_size_buf == 0, "oversize frame leaves request_size_buf == 0");
    CHECK(h.listener->block_list_size == 0, "oversize frame leaves block_list_size == 0");

    harness_deinit(&h);
}

/* ---- Direct helper guard test ---- */

static void test_block_list_get_first_guard(void) {
    TestHarness h;
    harness_init(&h, 256);

    FelicaListenerRequest req;
    memset(&req, 0, sizeof(req));

    const uint8_t short_lengths[] = {0, 1, 6, 10, 13};
    for(size_t i = 0; i < sizeof(short_lengths); i++) {
        req.base.length = short_lengths[i];
        h.listener->request_size_buf = 0xFF;
        const FelicaBlockListElement* elem =
            felica_listener_block_list_item_get_first(h.listener, &req);
        CHECK(elem == NULL, "felica_listener_block_list_item_get_first returns NULL for len < 14");
        CHECK(
            h.listener->request_size_buf == 0,
            "felica_listener_block_list_item_get_first resets request_size_buf to 0");
    }

    harness_deinit(&h);
}

/* ---- Stale state cleanup after valid frame ---- */

static void test_truncated_after_valid_frame_clears_state(void) {
    TestHarness h;
    harness_init(&h, 256);

    static const uint8_t valid_read[16] = {
        0x10,
        0x06,
        0x01,
        0x02,
        0x03,
        0x04,
        0x05,
        0x06,
        0x07,
        0x08,
        0x01,
        0x0B,
        0x00,
        0x01,
        0x80,
        0x00,
    };
    harness_send_frame(&h, valid_read, sizeof(valid_read));
    CHECK(h.nfc.tx_calls == 1, "initial valid Read succeeds");
    CHECK(h.listener->block_list_size == 2, "valid Read sets block_list_size == 2");

    h.nfc.tx_calls = 0;
    static const uint8_t short_read[10] = {
        0x0A, 0x06, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08};
    harness_send_frame(&h, short_read, sizeof(short_read));
    CHECK(h.nfc.tx_calls == 0, "subsequent truncated frame rejected");
    CHECK(h.listener->request_size_buf == 0, "request_size_buf == 0 after truncated frame");
    CHECK(h.listener->block_list_size == 0, "block_list_size == 0 after truncated frame");

    harness_deinit(&h);
}

int main(void) {
    test_polling_valid_and_invalid_lengths();
    test_valid_read_and_write_frames();
    test_truncated_frames_rejected();
    test_max_rx_buffer_and_overflow();
    test_block_list_get_first_guard();
    test_truncated_after_valid_frame_clears_state();

    if(failures != 0) {
        fprintf(stderr, "nfc_felica_listener: %d failure(s)\n", failures);
        return 1;
    }
    printf("nfc_felica_listener: all tests passed\n");
    return 0;
}
