/* Host regression test for FeliCa poller response frame length and protocol validation. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <furi.h>
#include <nfc/nfc.h>
#include <nfc/helpers/felica_crc.h>
#include <nfc/protocols/felica/felica.h>
#include <nfc/protocols/felica/felica_poller.h>
#include <nfc/protocols/felica/felica_poller_i.h>

/* ---- Mock NFC transport ---- */

struct Nfc {
    const uint8_t* next_rx;
    size_t next_rx_len;
    bool append_crc;
    NfcError next_err;
    size_t trx_calls;
};

NfcError
    nfc_poller_trx(Nfc* instance, const BitBuffer* tx_buffer, BitBuffer* rx_buffer, uint32_t fwt) {
    (void)tx_buffer;
    (void)fwt;
    instance->trx_calls++;
    if(instance->next_err != NfcErrorNone) {
        return instance->next_err;
    }
    bit_buffer_copy_bytes(rx_buffer, instance->next_rx, instance->next_rx_len);
    if(instance->append_crc) {
        felica_crc_append(rx_buffer);
    }
    return NfcErrorNone;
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
    FelicaPoller poller;
} TestHarness;

static void harness_init(TestHarness* h) {
    memset(h, 0, sizeof(*h));
    h->poller.nfc = &h->nfc;
    h->poller.data = &h->data;
    h->poller.tx_buffer = bit_buffer_alloc(FELICA_POLLER_MAX_BUFFER_SIZE);
    h->poller.rx_buffer = bit_buffer_alloc(FELICA_POLLER_MAX_BUFFER_SIZE);
    for(size_t i = 0; i < sizeof(h->data.idm.data); i++) {
        h->data.idm.data[i] = (uint8_t)(i + 1);
    }
}

static void harness_deinit(TestHarness* h) {
    bit_buffer_free(h->poller.tx_buffer);
    bit_buffer_free(h->poller.rx_buffer);
}

static void harness_set_rx(TestHarness* h, const uint8_t* frame, size_t len) {
    h->nfc.next_rx = frame;
    h->nfc.next_rx_len = len;
    h->nfc.append_crc = true;
    h->nfc.next_err = NfcErrorNone;
}

/* ---- Polling tests ---- */

static void test_polling_17_byte_frame_rejected(void) {
    TestHarness h;
    harness_init(&h);

    /* 17-byte polling response (1 byte short of 18B header+IDm+PMm) */
    static const uint8_t short_poll_resp[17] = {
        0x11,
        0x01,
        0x01,
        0x02,
        0x03,
        0x04,
        0x05,
        0x06,
        0x07,
        0x08,
        0xAA,
        0xBB,
        0xCC,
        0xDD,
        0xEE,
        0xFF,
        0x11,
    };
    harness_set_rx(&h, short_poll_resp, sizeof(short_poll_resp));

    const FelicaPollerPollingCommand cmd = {
        .system_code = FELICA_SYSTEM_CODE_CODE,
        .request_code = 0,
        .time_slot = FELICA_TIME_SLOT_1,
    };
    FelicaPollerPollingResponse resp;
    memset(&resp, 0x5A, sizeof(resp));

    FelicaError err = felica_poller_polling(&h.poller, &cmd, &resp);
    CHECK(err == FelicaErrorProtocol, "17-byte polling frame returns FelicaErrorProtocol");

    harness_deinit(&h);
}

static void test_polling_1_byte_frame_rejected(void) {
    TestHarness h;
    harness_init(&h);

    /* 1-byte polling response (must not OOB-read byte 1) */
    static const uint8_t one_byte_resp[1] = {0x01};
    harness_set_rx(&h, one_byte_resp, sizeof(one_byte_resp));

    const FelicaPollerPollingCommand cmd = {
        .system_code = FELICA_SYSTEM_CODE_CODE,
        .request_code = 0,
        .time_slot = FELICA_TIME_SLOT_1,
    };
    FelicaPollerPollingResponse resp;
    memset(&resp, 0, sizeof(resp));

    FelicaError err = felica_poller_polling(&h.poller, &cmd, &resp);
    CHECK(err == FelicaErrorProtocol, "1-byte polling frame returns FelicaErrorProtocol");

    harness_deinit(&h);
}

static void test_polling_wrong_resp_code_rejected(void) {
    TestHarness h;
    harness_init(&h);

    static const uint8_t bad_code_resp[18] = {
        0x12,
        0x02,
        0x01,
        0x02,
        0x03,
        0x04,
        0x05,
        0x06,
        0x07,
        0x08,
        0xAA,
        0xBB,
        0xCC,
        0xDD,
        0xEE,
        0xFF,
        0x11,
        0x22,
    };
    harness_set_rx(&h, bad_code_resp, sizeof(bad_code_resp));

    const FelicaPollerPollingCommand cmd = {
        .system_code = FELICA_SYSTEM_CODE_CODE,
        .request_code = 0,
        .time_slot = FELICA_TIME_SLOT_1,
    };
    FelicaPollerPollingResponse resp;
    memset(&resp, 0, sizeof(resp));

    FelicaError err = felica_poller_polling(&h.poller, &cmd, &resp);
    CHECK(err == FelicaErrorProtocol, "wrong polling response code returns FelicaErrorProtocol");

    harness_deinit(&h);
}

static void test_polling_valid_18_and_20_byte_frames(void) {
    TestHarness h;
    harness_init(&h);

    static const uint8_t valid_18[18] = {
        0x12,
        0x01,
        0x01,
        0x02,
        0x03,
        0x04,
        0x05,
        0x06,
        0x07,
        0x08,
        0xAA,
        0xBB,
        0xCC,
        0xDD,
        0xEE,
        0xFF,
        0x11,
        0x22,
    };
    harness_set_rx(&h, valid_18, sizeof(valid_18));

    const FelicaPollerPollingCommand cmd = {
        .system_code = FELICA_SYSTEM_CODE_CODE,
        .request_code = 0,
        .time_slot = FELICA_TIME_SLOT_1,
    };
    FelicaPollerPollingResponse resp;
    memset(&resp, 0, sizeof(resp));

    FelicaError err = felica_poller_polling(&h.poller, &cmd, &resp);
    CHECK(err == FelicaErrorNone, "valid 18-byte polling frame succeeds");
    CHECK(memcmp(resp.idm.data, &valid_18[2], sizeof(FelicaIDm)) == 0, "18-byte IDm matches");
    CHECK(memcmp(resp.pmm.data, &valid_18[10], sizeof(FelicaPMm)) == 0, "18-byte PMm matches");

    /* 20-byte polling response with 2-byte Request Data */
    static const uint8_t valid_20[20] = {
        0x14, 0x01, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18,
        0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28, 0x88, 0xB4,
    };
    harness_set_rx(&h, valid_20, sizeof(valid_20));
    memset(&resp, 0, sizeof(resp));

    err = felica_poller_polling(&h.poller, &cmd, &resp);
    CHECK(err == FelicaErrorNone, "valid 20-byte polling frame succeeds");
    CHECK(memcmp(resp.idm.data, &valid_20[2], sizeof(FelicaIDm)) == 0, "20-byte IDm matches");
    CHECK(memcmp(resp.pmm.data, &valid_20[10], sizeof(FelicaPMm)) == 0, "20-byte PMm matches");

    harness_deinit(&h);
}

/* ---- Read Without Encryption tests ---- */

static void test_read_blocks_truncated_and_malformed(void) {
    TestHarness h;
    harness_init(&h);

    const uint8_t block_list[1] = {0x00};
    FelicaPollerReadCommandResponse* resp = NULL;

    /* 1. Frame shorter than 12-byte FelicaCommandResponseHeader */
    static const uint8_t short_header[11] = {
        0x0B,
        0x07,
        0x01,
        0x02,
        0x03,
        0x04,
        0x05,
        0x06,
        0x07,
        0x08,
        0x00,
    };
    harness_set_rx(&h, short_header, sizeof(short_header));
    FelicaError err =
        felica_poller_read_blocks(&h.poller, 1, block_list, FELICA_SERVICE_RO_ACCESS, &resp);
    CHECK(err == FelicaErrorProtocol, "11-byte read response returns FelicaErrorProtocol");
    CHECK(resp == NULL, "response_ptr untouched on 11-byte read failure");

    /* 2. Wrong response code (0x09 instead of 0x07) */
    static const uint8_t wrong_code[29] = {
        0x1D,
        0x09,
        0x01,
        0x02,
        0x03,
        0x04,
        0x05,
        0x06,
        0x07,
        0x08,
        0x00,
        0x00,
        0x01,
    };
    harness_set_rx(&h, wrong_code, sizeof(wrong_code));
    err = felica_poller_read_blocks(&h.poller, 1, block_list, FELICA_SERVICE_RO_ACCESS, &resp);
    CHECK(err == FelicaErrorProtocol, "wrong read response_code returns FelicaErrorProtocol");
    CHECK(resp == NULL, "response_ptr untouched on wrong read response_code");

    /* 3. 12-byte frame with SF1=0 (missing block_count byte) */
    static const uint8_t missing_block_count[12] = {
        0x0C,
        0x07,
        0x01,
        0x02,
        0x03,
        0x04,
        0x05,
        0x06,
        0x07,
        0x08,
        0x00,
        0x00,
    };
    harness_set_rx(&h, missing_block_count, sizeof(missing_block_count));
    err = felica_poller_read_blocks(&h.poller, 1, block_list, FELICA_SERVICE_RO_ACCESS, &resp);
    CHECK(err == FelicaErrorProtocol, "12-byte SF1=0 read frame returns FelicaErrorProtocol");
    CHECK(resp == NULL, "response_ptr untouched on 12-byte SF1=0 read failure");

    /* 4. 13-byte Read Without Encryption response (SF1=0, SF2=0, block_count=1, 0 data bytes) */
    static const uint8_t short_read_resp[13] = {
        0x0D,
        0x07,
        0x01,
        0x02,
        0x03,
        0x04,
        0x05,
        0x06,
        0x07,
        0x08,
        0x00,
        0x00,
        0x01,
    };
    harness_set_rx(&h, short_read_resp, sizeof(short_read_resp));
    err = felica_poller_read_blocks(&h.poller, 1, block_list, FELICA_SERVICE_RO_ACCESS, &resp);
    CHECK(
        err == FelicaErrorProtocol,
        "13-byte SF1=0 block_count=1 read frame returns FelicaErrorProtocol");
    CHECK(resp == NULL, "response_ptr untouched on 13-byte truncated read");

    /* 5. Truncated by 1 data byte (28 bytes instead of 29 for 1 block) */
    uint8_t truncated_data[28];
    memset(truncated_data, 0xAA, sizeof(truncated_data));
    memcpy(truncated_data, short_read_resp, sizeof(short_read_resp));
    truncated_data[0] = sizeof(truncated_data);
    harness_set_rx(&h, truncated_data, sizeof(truncated_data));
    err = felica_poller_read_blocks(&h.poller, 1, block_list, FELICA_SERVICE_RO_ACCESS, &resp);
    CHECK(err == FelicaErrorProtocol, "28-byte 1-block read frame returns FelicaErrorProtocol");

    /* 6. Mismatched block_count (requested 1, card claims 2 with 45 bytes) */
    uint8_t mismatched_count[13 + 2 * FELICA_DATA_BLOCK_SIZE];
    memset(mismatched_count, 0xBB, sizeof(mismatched_count));
    memcpy(mismatched_count, short_read_resp, sizeof(short_read_resp));
    mismatched_count[0] = sizeof(mismatched_count);
    mismatched_count[12] = 2;
    harness_set_rx(&h, mismatched_count, sizeof(mismatched_count));
    err = felica_poller_read_blocks(&h.poller, 1, block_list, FELICA_SERVICE_RO_ACCESS, &resp);
    CHECK(err == FelicaErrorProtocol, "mismatched block_count returns FelicaErrorProtocol");

    harness_deinit(&h);
}

static void test_read_blocks_valid_success_and_error_responses(void) {
    TestHarness h;
    harness_init(&h);

    const uint8_t block_list[1] = {0x00};
    FelicaPollerReadCommandResponse* resp = NULL;

    /* Valid 12-byte error response (SF1 != 0 omits block_count and data[]) */
    static const uint8_t card_err_resp[12] = {
        0x0C,
        0x07,
        0x01,
        0x02,
        0x03,
        0x04,
        0x05,
        0x06,
        0x07,
        0x08,
        0xFF,
        0xA8,
    };
    harness_set_rx(&h, card_err_resp, sizeof(card_err_resp));
    FelicaError err =
        felica_poller_read_blocks(&h.poller, 1, block_list, FELICA_SERVICE_RO_ACCESS, &resp);
    CHECK(err == FelicaErrorNone, "valid 12-byte SF1!=0 read response succeeds");
    CHECK(
        resp != NULL && resp->SF1 == 0xFF && resp->SF2 == 0xA8, "SF1/SF2 preserved on card error");

    /* Valid 1-block response (13 + 16 = 29 bytes) */
    uint8_t valid_1block[13 + FELICA_DATA_BLOCK_SIZE];
    memset(valid_1block, 0, sizeof(valid_1block));
    valid_1block[0] = sizeof(valid_1block);
    valid_1block[1] = FELICA_CMD_READ_WITHOUT_ENCRYPTION + 1;
    valid_1block[10] = 0x00;
    valid_1block[11] = 0x00;
    valid_1block[12] = 0x01;
    for(size_t i = 0; i < FELICA_DATA_BLOCK_SIZE; i++) {
        valid_1block[13 + i] = (uint8_t)(0x40 + i);
    }
    resp = NULL;
    harness_set_rx(&h, valid_1block, sizeof(valid_1block));
    err = felica_poller_read_blocks(&h.poller, 1, block_list, FELICA_SERVICE_RO_ACCESS, &resp);
    CHECK(err == FelicaErrorNone, "valid 29-byte 1-block read response succeeds");
    CHECK(resp != NULL && resp->block_count == 1, "1-block response block_count == 1");
    CHECK(
        resp != NULL && memcmp(resp->data, &valid_1block[13], FELICA_DATA_BLOCK_SIZE) == 0,
        "1-block response data matches");

    /* Valid 3-block response (13 + 48 = 61 bytes) */
    const uint8_t three_blocks[3] = {
        FELICA_BLOCK_INDEX_ID,
        FELICA_BLOCK_INDEX_WCNT,
        FELICA_BLOCK_INDEX_MAC_A,
    };
    uint8_t valid_3blocks[13 + 3 * FELICA_DATA_BLOCK_SIZE];
    memset(valid_3blocks, 0x33, sizeof(valid_3blocks));
    valid_3blocks[0] = sizeof(valid_3blocks);
    valid_3blocks[1] = FELICA_CMD_READ_WITHOUT_ENCRYPTION + 1;
    valid_3blocks[10] = 0x00;
    valid_3blocks[11] = 0x00;
    valid_3blocks[12] = 0x03;
    resp = NULL;
    harness_set_rx(&h, valid_3blocks, sizeof(valid_3blocks));
    err = felica_poller_read_blocks(&h.poller, 3, three_blocks, FELICA_SERVICE_RO_ACCESS, &resp);
    CHECK(err == FelicaErrorNone, "valid 61-byte 3-block read response succeeds");
    CHECK(resp != NULL && resp->block_count == 3, "3-block response block_count == 3");

    harness_deinit(&h);
}

/* ---- Write Without Encryption tests ---- */

static void test_write_blocks_short_malformed_and_valid(void) {
    TestHarness h;
    harness_init(&h);

    const uint8_t block_list[1] = {FELICA_BLOCK_INDEX_RC};
    const uint8_t write_data[FELICA_DATA_BLOCK_SIZE] = {0};
    FelicaPollerWriteCommandResponse* resp = NULL;

    /* 1. Short write response (11 bytes < 12) */
    static const uint8_t short_write_resp[11] = {
        0x0B,
        0x09,
        0x01,
        0x02,
        0x03,
        0x04,
        0x05,
        0x06,
        0x07,
        0x08,
        0x00,
    };
    harness_set_rx(&h, short_write_resp, sizeof(short_write_resp));
    FelicaError err = felica_poller_write_blocks(&h.poller, 1, block_list, write_data, &resp);
    CHECK(err == FelicaErrorProtocol, "11-byte write response returns FelicaErrorProtocol");
    CHECK(resp == NULL, "response_ptr untouched on short write response");

    /* 2. 1-byte write response */
    static const uint8_t one_byte_write[1] = {0x01};
    harness_set_rx(&h, one_byte_write, sizeof(one_byte_write));
    err = felica_poller_write_blocks(&h.poller, 1, block_list, write_data, &resp);
    CHECK(err == FelicaErrorProtocol, "1-byte write response returns FelicaErrorProtocol");

    /* 3. Wrong response code (0x07 instead of 0x09) */
    static const uint8_t wrong_write_code[12] = {
        0x0C,
        0x07,
        0x01,
        0x02,
        0x03,
        0x04,
        0x05,
        0x06,
        0x07,
        0x08,
        0x00,
        0x00,
    };
    harness_set_rx(&h, wrong_write_code, sizeof(wrong_write_code));
    err = felica_poller_write_blocks(&h.poller, 1, block_list, write_data, &resp);
    CHECK(err == FelicaErrorProtocol, "wrong write response_code returns FelicaErrorProtocol");
    CHECK(resp == NULL, "response_ptr untouched on wrong write response_code");

    /* 4. Valid 12-byte write response */
    static const uint8_t valid_write_resp[12] = {
        0x0C,
        0x09,
        0x01,
        0x02,
        0x03,
        0x04,
        0x05,
        0x06,
        0x07,
        0x08,
        0x00,
        0x00,
    };
    harness_set_rx(&h, valid_write_resp, sizeof(valid_write_resp));
    err = felica_poller_write_blocks(&h.poller, 1, block_list, write_data, &resp);
    CHECK(err == FelicaErrorNone, "valid 12-byte write response succeeds");
    CHECK(resp != NULL && resp->SF1 == 0 && resp->SF2 == 0, "valid write response SF1/SF2 == 0");

    harness_deinit(&h);
}

int main(void) {
    test_polling_17_byte_frame_rejected();
    test_polling_1_byte_frame_rejected();
    test_polling_wrong_resp_code_rejected();
    test_polling_valid_18_and_20_byte_frames();
    test_read_blocks_truncated_and_malformed();
    test_read_blocks_valid_success_and_error_responses();
    test_write_blocks_short_malformed_and_valid();

    if(failures != 0) {
        fprintf(stderr, "nfc_felica_poller: %d failure(s)\n", failures);
        return 1;
    }
    printf("nfc_felica_poller: all tests passed\n");
    return 0;
}
