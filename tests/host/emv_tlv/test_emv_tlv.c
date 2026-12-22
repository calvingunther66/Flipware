#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <lib/nfc/protocols/emv/emv_poller_i.h>

#define EMV_TEST_BUF_SIZE  (512U)
#define MAX_MOCK_RESPONSES (32U)

typedef struct {
    const uint8_t* data;
    size_t len;
    Iso14443_4aError err;
} MockResponse;

static MockResponse g_responses[MAX_MOCK_RESPONSES];
static size_t g_response_count = 0;
static size_t g_response_idx = 0;
static uint8_t g_last_tx[EMV_TEST_BUF_SIZE];
static size_t g_last_tx_len = 0;

static void mock_reset(void) {
    memset(g_responses, 0, sizeof(g_responses));
    g_response_count = 0;
    g_response_idx = 0;
    memset(g_last_tx, 0, sizeof(g_last_tx));
    g_last_tx_len = 0;
}

static void mock_push_response(const uint8_t* data, size_t len) {
    assert(g_response_count < MAX_MOCK_RESPONSES);
    g_responses[g_response_count].data = data;
    g_responses[g_response_count].len = len;
    g_responses[g_response_count].err = Iso14443_4aErrorNone;
    g_response_count++;
}

Iso14443_4aError iso14443_4a_poller_send_block_pwt_ext(
    Iso14443_4aPoller* instance,
    const BitBuffer* tx_buffer,
    BitBuffer* rx_buffer) {
    UNUSED(instance);
    g_last_tx_len = bit_buffer_get_size_bytes(tx_buffer);
    if(g_last_tx_len > sizeof(g_last_tx)) g_last_tx_len = sizeof(g_last_tx);
    if(g_last_tx_len > 0) {
        memcpy(g_last_tx, bit_buffer_get_data(tx_buffer), g_last_tx_len);
    }

    assert(g_response_idx < g_response_count);
    MockResponse resp = g_responses[g_response_idx++];
    bit_buffer_reset(rx_buffer);
    if(resp.err != Iso14443_4aErrorNone) {
        return resp.err;
    }
    if(resp.len > 0) {
        bit_buffer_copy_bytes(rx_buffer, resp.data, resp.len);
    }
    return Iso14443_4aErrorNone;
}

typedef struct {
    EmvPoller poller;
    EmvData data;
} TestHarness;

static void harness_init(TestHarness* h) {
    memset(h, 0, sizeof(*h));
    h->poller.data = &h->data;
    h->poller.tx_buffer = bit_buffer_alloc(EMV_TEST_BUF_SIZE);
    h->poller.rx_buffer = bit_buffer_alloc(EMV_TEST_BUF_SIZE);
    mock_reset();
}

static void harness_deinit(TestHarness* h) {
    bit_buffer_free(h->poller.tx_buffer);
    bit_buffer_free(h->poller.rx_buffer);
}

static void assert_ppse_rejects_and_preserves_app(const uint8_t* payload, size_t len) {
    TestHarness h;
    harness_init(&h);

    EmvApplication before;
    memset(&before, 0xA5, sizeof(before));
    before.cardholder_name[0] = '\0';
    h.data.emv_application = before;

    mock_push_response(payload, len);
    EmvError err = emv_poller_select_ppse(&h.poller);
    assert(err == EmvErrorProtocol);
    assert(memcmp(&h.data.emv_application, &before, sizeof(before)) == 0);

    harness_deinit(&h);
}

/* 1. The four local-proof payloads from the vulnerability report */
static void test_poc_payloads(void) {
    // Track 1 equiv overflow (tlen = 100 > sizeof(track_1_equiv[80]))
    uint8_t track1_poc[2 + 100 + 2];
    track1_poc[0] = EMV_TAG_TRACK_1_EQUIV;
    track1_poc[1] = 100;
    memset(&track1_poc[2], 'A', 100);
    track1_poc[102] = 0x90;
    track1_poc[103] = 0x00;
    assert_ppse_rejects_and_preserves_app(track1_poc, sizeof(track1_poc));

    // Track 2 equiv overflow (tlen = 32 -> 64 ASCII chars > track_2_equiv[41])
    uint8_t track2_poc[2 + 32 + 2];
    track2_poc[0] = EMV_TAG_TRACK_2_EQUIV;
    track2_poc[1] = 32;
    memset(&track2_poc[2], 0x12, 32);
    track2_poc[34] = 0x90;
    track2_poc[35] = 0x00;
    assert_ppse_rejects_and_preserves_app(track2_poc, sizeof(track2_poc));

    // AID heap overflow (tlen = 32 > sizeof(app->aid[16]))
    uint8_t aid_poc[2 + 32 + 2];
    aid_poc[0] = EMV_TAG_AID;
    aid_poc[1] = 32;
    memset(&aid_poc[2], 'B', 32);
    aid_poc[34] = 0x90;
    aid_poc[35] = 0x00;
    assert_ppse_rejects_and_preserves_app(aid_poc, sizeof(aid_poc));

    // GPO Format 1 underflow (tlen = 0 and tlen = 1)
    const uint8_t gpo0_poc[] = {EMV_TAG_GPO_FMT1, 0x00, 0x90, 0x00};
    assert_ppse_rejects_and_preserves_app(gpo0_poc, sizeof(gpo0_poc));

    const uint8_t gpo1_poc[] = {EMV_TAG_GPO_FMT1, 0x01, 0xAA, 0x90, 0x00};
    assert_ppse_rejects_and_preserves_app(gpo1_poc, sizeof(gpo1_poc));
}

/* 2. Valid compliant EMV flows */
static void test_valid_emv_flows(void) {
    TestHarness h;
    harness_init(&h);

    // Compliant PPSE response: 6F -> (84 unknown DF name, A5 -> BF0C -> 61 -> (4F AID, 50 Label, 87 Priority)) + 90 00
    const uint8_t ppse_resp[] = {
        0x6F, 0x26, // FCI Template (38 bytes)
        0x84, 0x0E, '2',  'P',  'A',  'Y',  '.',  'S',  'Y',
        'S',  '.',  'D',  'D',  'F',  '0',  '1',  0xA5, 0x14, // FCI Proprietary (20 bytes)
        0xBF, 0x0C, 0x11, // FCI Issuer Discretionary (17 bytes)
        0x61, 0x0F, // Application Template (15 bytes)
        0x4F, 0x07, 0xA0, 0x00, 0x00, 0x00, 0x03, 0x10, 0x10, // AID (7 bytes)
        0x50, 0x04, 'V',  'I',  'S',  'A', // App Label
        0x87, 0x01, 0x01, // Priority
        0x90, 0x00,
    };
    mock_push_response(ppse_resp, sizeof(ppse_resp));
    assert(emv_poller_select_ppse(&h.poller) == EmvErrorNone);
    assert(h.data.emv_application.aid_len == 7);
    assert(h.data.emv_application.aid[0] == 0xA0);
    assert(h.data.emv_application.aid[6] == 0x10);
    assert(strcmp(h.data.emv_application.application_label, "VISA") == 0);
    assert(h.data.emv_application.priority == 1);

    // Select Application response with 9F12 (App Name), 9F38 (PDOL), 9F4D (Log Entry), 5F25, 5F28, 9F42
    const uint8_t select_app_resp[] = {
        0x6F, 0x2B, // 43 bytes
        0xA5, 0x29, // 41 bytes
        0x9F, 0x12, 0x05, 'D',  'E',  'B',  'I',  'T',  0x9F, 0x38,
        0x09, 0x9F, 0x66, 0x04, 0x9F, 0x1A, 0x02, 0xDF, 0x01, 0x02, // 2 known + 1 unknown PDOL tag
        0x9F, 0x4D, 0x02, 0x0B, 0x02, // Log SFI 0x0B, 2 records
        0x5F, 0x25, 0x03, 0x24, 0x01, 0x15, // Effective date
        0x5F, 0x28, 0x02, 0x08, 0x40, // Country code 0x0840
        0x9F, 0x42, 0x02, 0x08, 0x40, // Currency code 0x0840
        0x90, 0x00,
    };
    mock_push_response(select_app_resp, sizeof(select_app_resp));
    assert(emv_poller_select_application(&h.poller) == EmvErrorNone);
    assert(strcmp(h.data.emv_application.application_name, "DEBIT") == 0);
    assert(h.data.emv_application.pdol.size == 9);
    assert(h.data.emv_application.log_sfi == 0x0B);
    assert(h.data.emv_application.log_records == 2);
    assert(h.data.emv_application.effective_year == 0x24);
    assert(h.data.emv_application.effective_month == 0x01);
    assert(h.data.emv_application.effective_day == 0x15);
    assert(h.data.emv_application.country_code == 0x0840);
    assert(h.data.emv_application.currency_code == 0x0840);

    // GPO Format 1 response (80): 2-byte AIP + 4-byte AFL (SFI 2, records 1..1)
    const uint8_t gpo_fmt1_resp[] = {
        0x80,
        0x06,
        0x38,
        0x00,
        0x10,
        0x01,
        0x01,
        0x00,
        0x90,
        0x00,
    };
    mock_push_response(gpo_fmt1_resp, sizeof(gpo_fmt1_resp));
    assert(emv_poller_get_processing_options(&h.poller) == EmvErrorNone);
    // Verify PDOL TX payload: 80 A8 00 00 Lc(10) 83 08 <9F66:4> <9F1A:2> <DF01:00 00> 00
    assert(g_last_tx_len == 4 + 1 + 2 + 8 + 1);
    assert(g_last_tx[4] == 10);
    assert(g_last_tx[5] == 0x83);
    assert(g_last_tx[6] == 8);
    assert(g_last_tx[7] == 0x79 && g_last_tx[10] == 0x80); // 9F66
    assert(g_last_tx[11] == 0x01 && g_last_tx[12] == 0x24); // 9F1A
    assert(g_last_tx[13] == 0x00 && g_last_tx[14] == 0x00); // unknown DF01 zero-filled
    assert(h.data.emv_application.afl.size == 4);

    // GPO Format 2 response (77 -> 82 AIP + 94 AFL)
    const uint8_t gpo_fmt2_resp[] = {
        0x77,
        0x0A,
        0x82,
        0x02,
        0x1C,
        0x00,
        0x94,
        0x04,
        0x10,
        0x01,
        0x01,
        0x00,
        0x90,
        0x00,
    };
    mock_push_response(gpo_fmt2_resp, sizeof(gpo_fmt2_resp));
    assert(emv_poller_get_processing_options(&h.poller) == EmvErrorNone);
    assert(h.data.emv_application.application_interchange_profile[0] == 0x1C);
    assert(h.data.emv_application.afl.size == 4);

    // Read AFL record with Track 2 (57), Cardholder Name (5F20), Exp Date (5F24), Track 1 (56)
    const uint8_t sfi_record_resp[] = {
        0x70, 0x30, // 48 bytes
        0x57, 0x0E, 0x41, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0xD2, 0x81, 0x22,
        0x01, 0x12, 0x3F, 0x5F, 0x20, 0x0A, 'D',  'O',  'E',  '/',  'J',  'O',  'H',
        'N',  ' ',  ' ',  0x5F, 0x24, 0x03, 0x28, 0x12, 0x31, 0x56, 0x0B, 'B',  '4',
        '1',  '1',  '1',  '^',  'D',  'O',  'E',  '^',  '2',  0x90, 0x00,
    };
    mock_push_response(sfi_record_resp, sizeof(sfi_record_resp));
    uint16_t read_mask = 0;
    assert(emv_poller_read_afl(&h.poller, false, &read_mask) == EmvErrorNone);
    assert(h.data.emv_application.pan_len == 8);
    assert(h.data.emv_application.pan[0] == 0x41);
    assert(strcmp(h.data.emv_application.cardholder_name, "DOE/JOHN") == 0);
    assert(h.data.emv_application.exp_year == 0x28);
    assert(h.data.emv_application.exp_month == 0x12);
    assert(h.data.emv_application.exp_day == 0x31);

    // GET DATA: PIN try counter (9F17) and Last Online ATC (9F13)
    const uint8_t pin_resp[] = {0x9F, 0x17, 0x01, 0x03, 0x90, 0x00};
    mock_push_response(pin_resp, sizeof(pin_resp));
    assert(emv_poller_get_pin_try_counter(&h.poller) == EmvErrorNone);
    assert(h.data.emv_application.pin_try_counter == 3);

    const uint8_t atc_resp[] = {0x9F, 0x13, 0x02, 0x00, 0x42, 0x90, 0x00};
    mock_push_response(atc_resp, sizeof(atc_resp));
    assert(emv_poller_get_last_online_atc(&h.poller) == EmvErrorNone);
    assert(h.data.emv_application.last_online_atc == 0x0042);

    // Read log entries (exercising emv_decode_tl)
    // Log format: 9F36(2) 9F02(6) 9F1A(2) 5F2A(2) 9A(3) 9F21(3) -> 18 bytes per record
    const uint8_t log_fmt_resp[] = {
        0x9F, 0x4F, 0x11, 0x9F, 0x36, 0x02, 0x9F, 0x02, 0x06, 0x9F, 0x1A,
        0x02, 0x5F, 0x2A, 0x02, 0x9A, 0x03, 0x9F, 0x21, 0x03, 0x90, 0x00,
    };
    const uint8_t log_rec1[] = {
        0x00, 0x05, // ATC
        0x00, 0x00, 0x00, 0x00, 0x10, 0x00, // Amount
        0x08, 0x40, // Country
        0x08, 0x40, // Currency
        0x25, 0x06, 0x01, // Date
        0x12, 0x34, 0x56, // Time
        0x90, 0x00,
    };
    mock_push_response(log_fmt_resp, sizeof(log_fmt_resp));
    mock_push_response(log_rec1, sizeof(log_rec1));
    mock_push_response(log_rec1, sizeof(log_rec1));
    assert(emv_poller_read_log_entry(&h.poller) == EmvErrorNone);
    assert(h.data.emv_application.active_tr == 2);
    assert(h.data.emv_application.trans[0].atc == 5);
    assert(h.data.emv_application.trans[0].country == 0x0840);
    assert(h.data.emv_application.trans[0].currency == 0x0840);

    harness_deinit(&h);
}

/* 3. Truncated headers, unsupported lengths, and uint8_t wraparound */
static void test_header_and_length_bounds(void) {
    // Empty response
    assert_ppse_rejects_and_preserves_app(NULL, 0);

    // ISO 7816 error status words
    const uint8_t sw_not_found[] = {0x6A, 0x82};
    assert_ppse_rejects_and_preserves_app(sw_not_found, sizeof(sw_not_found));
    const uint8_t sw_wrong_len[] = {0x6C, 0x10};
    assert_ppse_rejects_and_preserves_app(sw_wrong_len, sizeof(sw_wrong_len));
    const uint8_t sw_more_bytes[] = {0x61, 0x08};
    assert_ppse_rejects_and_preserves_app(sw_more_bytes, sizeof(sw_more_bytes));

    // Truncated 1-byte tag (missing length)
    const uint8_t trunc1[] = {0x4F};
    assert_ppse_rejects_and_preserves_app(trunc1, sizeof(trunc1));

    // Truncated 2-byte tag (missing second tag byte)
    const uint8_t trunc2[] = {0x9F};
    assert_ppse_rejects_and_preserves_app(trunc2, sizeof(trunc2));

    // Truncated 2-byte tag (missing length)
    const uint8_t trunc3[] = {0x9F, 0x12};
    assert_ppse_rejects_and_preserves_app(trunc3, sizeof(trunc3));

    // Unsupported 3-byte tag (bit 7 set on second byte)
    const uint8_t tag3[] = {0x9F, 0x81, 0x01, 0x01, 0xAA, 0x90, 0x00};
    assert_ppse_rejects_and_preserves_app(tag3, sizeof(tag3));

    // Truncated long length (0x81 at EOF)
    const uint8_t trunc_long_len[] = {0x4F, 0x81};
    assert_ppse_rejects_and_preserves_app(trunc_long_len, sizeof(trunc_long_len));

    // Indefinite length 0x80 rejected
    const uint8_t indef_len[] = {0x6F, 0x80, 0x4F, 0x01, 0xAA, 0x00, 0x00};
    assert_ppse_rejects_and_preserves_app(indef_len, sizeof(indef_len));

    // Multi-byte length 0x82 rejected
    const uint8_t multibyte_len[] = {0x4F, 0x82, 0x00, 0x02, 0xAA, 0xBB, 0x90, 0x00};
    assert_ppse_rejects_and_preserves_app(multibyte_len, sizeof(multibyte_len));

    // Declared tlen exceeds remaining bytes
    const uint8_t overread[] = {0x4F, 0x08, 0x01, 0x02, 0x03, 0x90, 0x00};
    assert_ppse_rejects_and_preserves_app(overread, sizeof(overread));

    // Declared long length 0x81 0xFF exceeds remaining bytes
    const uint8_t overread_long[] = {0x50, 0x81, 0xFF, 'A', 'B', 0x90, 0x00};
    assert_ppse_rejects_and_preserves_app(overread_long, sizeof(overread_long));

    // Buffer > 255 bytes (previously truncated to uint8_t in emv_decode_response_tlv!)
    // Construct a 262-byte valid unknown tag chain + oversized AID at offset 258
    uint8_t big_buf[300];
    size_t pos = 0;
    // Unknown tag 0x84 with 120 bytes x 2 = 244 bytes
    big_buf[pos++] = 0x84;
    big_buf[pos++] = 120;
    memset(&big_buf[pos], 0x11, 120);
    pos += 120;
    big_buf[pos++] = 0x84;
    big_buf[pos++] = 120;
    memset(&big_buf[pos], 0x22, 120);
    pos += 120;
    // Now at pos = 244, add an oversized AID (tlen = 20 > 16) that spans past byte 256
    big_buf[pos++] = EMV_TAG_AID;
    big_buf[pos++] = 20;
    memset(&big_buf[pos], 0x33, 20);
    pos += 20;
    big_buf[pos++] = 0x90;
    big_buf[pos++] = 0x00;
    assert(pos == 268);
    assert_ppse_rejects_and_preserves_app(big_buf, pos);

    // Valid > 255 byte response (260 bytes total) with valid AID at the end succeeds without uint8_t wraparound
    TestHarness h;
    harness_init(&h);
    pos = 0;
    big_buf[pos++] = 0x84;
    big_buf[pos++] = 125;
    memset(&big_buf[pos], 0x11, 125);
    pos += 125;
    big_buf[pos++] = 0x84;
    big_buf[pos++] = 125;
    memset(&big_buf[pos], 0x22, 125);
    pos += 125;
    big_buf[pos++] = EMV_TAG_AID;
    big_buf[pos++] = 4;
    big_buf[pos++] = 0xA0;
    big_buf[pos++] = 0x00;
    big_buf[pos++] = 0x00;
    big_buf[pos++] = 0x04;
    big_buf[pos++] = 0x90;
    big_buf[pos++] = 0x00;
    assert(pos == 262);
    mock_push_response(big_buf, pos);
    assert(emv_poller_select_ppse(&h.poller) == EmvErrorNone);
    assert(h.data.emv_application.aid_len == 4);
    assert(h.data.emv_application.aid[3] == 0x04);
    harness_deinit(&h);
}

/* 4. Recursion depth cap */
static void test_recursion_depth(void) {
    // Build N nested 0x6F constructed tags wrapping a valid 4F AID
    // Depth 7 nested wrappers (depths 0..7) should succeed; depth 8 (triggers depth==8) should fail.
    uint8_t buf[256];

    // 7 wrappers -> leaf parsed at depth 7 (< 8) -> valid
    {
        TestHarness h;
        harness_init(&h);
        size_t depth = 7;
        size_t inner_len = 3; // 4F 01 AA
        size_t pos = 0;
        for(size_t d = 0; d < depth; d++) {
            buf[pos++] = 0x6F;
            buf[pos++] = (uint8_t)(inner_len + (depth - 1 - d) * 2);
        }
        buf[pos++] = EMV_TAG_AID;
        buf[pos++] = 1;
        buf[pos++] = 0xAA;
        buf[pos++] = 0x90;
        buf[pos++] = 0x00;
        mock_push_response(buf, pos);
        assert(emv_poller_select_ppse(&h.poller) == EmvErrorNone);
        assert(h.data.emv_application.aid_len == 1 && h.data.emv_application.aid[0] == 0xAA);
        harness_deinit(&h);
    }

    // 8 wrappers -> inner call at depth 8 (>= EMV_TLV_MAX_DEPTH) -> rejected
    {
        size_t depth = 8;
        size_t inner_len = 3;
        size_t pos = 0;
        for(size_t d = 0; d < depth; d++) {
            buf[pos++] = 0x6F;
            buf[pos++] = (uint8_t)(inner_len + (depth - 1 - d) * 2);
        }
        buf[pos++] = EMV_TAG_AID;
        buf[pos++] = 1;
        buf[pos++] = 0xAA;
        buf[pos++] = 0x90;
        buf[pos++] = 0x00;
        assert_ppse_rejects_and_preserves_app(buf, pos);
    }

    // 64 nested wrappers -> rejected cleanly without stack exhaustion
    {
        size_t depth = 64;
        size_t pos = 0;
        for(size_t d = 0; d < depth; d++) {
            buf[pos++] = 0x6F;
            buf[pos++] = (uint8_t)((depth - 1 - d) * 2);
        }
        buf[pos++] = 0x90;
        buf[pos++] = 0x00;
        assert_ppse_rejects_and_preserves_app(buf, pos);
    }
}

/* 5. Per-tag bounds checks in emv_decode_tlv_tag */
static void test_per_tag_bounds(void) {
    // EMV_TAG_LOG_FMT > 50
    uint8_t log_fmt_bad[3 + 51 + 2];
    log_fmt_bad[0] = 0x9F;
    log_fmt_bad[1] = 0x4F;
    log_fmt_bad[2] = 51;
    memset(&log_fmt_bad[3], 0x00, 51);
    log_fmt_bad[54] = 0x90;
    log_fmt_bad[55] = 0x00;
    assert_ppse_rejects_and_preserves_app(log_fmt_bad, sizeof(log_fmt_bad));

    // EMV_TAG_PRIORITY != 1
    const uint8_t prio_bad[] = {EMV_TAG_PRIORITY, 0x02, 0x01, 0x02, 0x90, 0x00};
    assert_ppse_rejects_and_preserves_app(prio_bad, sizeof(prio_bad));

    // EMV_TAG_APPL_INTERCHANGE_PROFILE != 2 (previously furi_check)
    const uint8_t aip_bad[] = {
        EMV_TAG_APPL_INTERCHANGE_PROFILE, 0x03, 0x01, 0x02, 0x03, 0x90, 0x00};
    assert_ppse_rejects_and_preserves_app(aip_bad, sizeof(aip_bad));

    // EMV_TAG_APPL_LABEL >= 17
    uint8_t label_bad[2 + 17 + 2];
    label_bad[0] = EMV_TAG_APPL_LABEL;
    label_bad[1] = 17;
    memset(&label_bad[2], 'L', 17);
    label_bad[19] = 0x90;
    label_bad[20] = 0x00;
    assert_ppse_rejects_and_preserves_app(label_bad, sizeof(label_bad));

    // EMV_TAG_APPL_NAME >= 17 (previously furi_check)
    uint8_t name_bad[3 + 17 + 2];
    name_bad[0] = 0x9F;
    name_bad[1] = 0x12;
    name_bad[2] = 17;
    memset(&name_bad[3], 'N', 17);
    name_bad[20] = 0x90;
    name_bad[21] = 0x00;
    assert_ppse_rejects_and_preserves_app(name_bad, sizeof(name_bad));

    // EMV_TAG_CARDHOLDER_NAME of 26 bytes, the EMV maximum -> truncated, and the PAN after it is kept
    {
        uint8_t ch_long[3 + 26 + 2 + 8 + 2];
        ch_long[0] = 0x5F;
        ch_long[1] = 0x20;
        ch_long[2] = 26;
        memset(&ch_long[3], 'C', 26);
        ch_long[29] = EMV_TAG_PAN;
        ch_long[30] = 8;
        memset(&ch_long[31], 0x41, 8);
        ch_long[39] = 0x90;
        ch_long[40] = 0x00;

        TestHarness h;
        harness_init(&h);
        mock_push_response(ch_long, sizeof(ch_long));
        assert(emv_poller_select_ppse(&h.poller) == EmvErrorNone);
        assert(strlen(h.data.emv_application.cardholder_name) == 24);
        assert(h.data.emv_application.pan_len == 8);
        harness_deinit(&h);
    }

    // EMV_TAG_PAN > 10
    uint8_t pan_bad[2 + 11 + 2];
    pan_bad[0] = EMV_TAG_PAN;
    pan_bad[1] = 11;
    memset(&pan_bad[2], 0x41, 11);
    pan_bad[13] = 0x90;
    pan_bad[14] = 0x00;
    assert_ppse_rejects_and_preserves_app(pan_bad, sizeof(pan_bad));

    // Track 2 with delimiter beyond pan[10] (x=10 -> pan_len=11 > 10, tlen=15)
    uint8_t trk2_big_pan[2 + 15 + 2];
    trk2_big_pan[0] = EMV_TAG_TRACK_2_EQUIV;
    trk2_big_pan[1] = 15;
    memset(&trk2_big_pan[2], 0x12, 11);
    trk2_big_pan[2 + 11] = 0xD2; // buff[x+1] at x=10
    trk2_big_pan[2 + 12] = 0x50;
    trk2_big_pan[2 + 13] = 0x12;
    trk2_big_pan[2 + 14] = 0x3F;
    trk2_big_pan[17] = 0x90;
    trk2_big_pan[18] = 0x00;
    assert_ppse_rejects_and_preserves_app(trk2_big_pan, sizeof(trk2_big_pan));

    // Track 2 short (tlen = 4) with delimiter near end: must not read buff[x+2]/buff[x+3] OOB
    {
        TestHarness h;
        harness_init(&h);
        const uint8_t trk2_short[] = {
            EMV_TAG_TRACK_2_EQUIV, 0x04, 0x12, 0x34, 0xD2, 0x50, 0x90, 0x00};
        mock_push_response(trk2_short, sizeof(trk2_short));
        assert(emv_poller_select_ppse(&h.poller) == EmvErrorNone);
        assert(h.data.emv_application.pan_len == 0);
        harness_deinit(&h);
    }

    // Fixed-width tags with wrong lengths
    const uint8_t eff_bad[] = {0x5F, 0x25, 0x02, 0x24, 0x01, 0x90, 0x00};
    assert_ppse_rejects_and_preserves_app(eff_bad, sizeof(eff_bad));

    const uint8_t exp_bad[] = {0x5F, 0x24, 0x02, 0x28, 0x12, 0x90, 0x00};
    assert_ppse_rejects_and_preserves_app(exp_bad, sizeof(exp_bad));

    const uint8_t curr_bad[] = {0x9F, 0x42, 0x01, 0x08, 0x90, 0x00};
    assert_ppse_rejects_and_preserves_app(curr_bad, sizeof(curr_bad));

    const uint8_t ctry_bad[] = {0x5F, 0x28, 0x01, 0x08, 0x90, 0x00};
    assert_ppse_rejects_and_preserves_app(ctry_bad, sizeof(ctry_bad));

    const uint8_t log_entry_bad[] = {0x9F, 0x4D, 0x01, 0x0B, 0x90, 0x00};
    assert_ppse_rejects_and_preserves_app(log_entry_bad, sizeof(log_entry_bad));

    const uint8_t lo_atc_bad[] = {0x9F, 0x13, 0x01, 0x00, 0x90, 0x00};
    assert_ppse_rejects_and_preserves_app(lo_atc_bad, sizeof(lo_atc_bad));

    const uint8_t atc_bad[] = {0x9F, 0x36, 0x01, 0x00, 0x90, 0x00};
    assert_ppse_rejects_and_preserves_app(atc_bad, sizeof(atc_bad));

    const uint8_t pin_bad[] = {0x9F, 0x17, 0x02, 0x03, 0x04, 0x90, 0x00};
    assert_ppse_rejects_and_preserves_app(pin_bad, sizeof(pin_bad));
}

/* 6. PDOL preparation bounds (emv_prepare_pdol via emv_poller_get_processing_options) */
static void test_pdol_bounds(void) {
    // Known tags requested longer than the terminal table (9F1A as 10 bytes) or at the full EMV
    // length (9F40 as 5 bytes) -> zero padded, no OOB read
    {
        TestHarness h;
        harness_init(&h);
        const uint8_t long_pdol[] = {0x9F, 0x1A, 0x0A, 0x9F, 0x40, 0x05};
        const uint8_t expected[] = {
            0x01, 0x24, 0, 0, 0, 0, 0, 0, 0, 0, 0x79, 0x00, 0x40, 0x80, 0x00};
        const uint8_t gpo_resp[] = {0x80, 0x06, 0x00, 0x00, 0x08, 0x01, 0x01, 0x00, 0x90, 0x00};
        memcpy(h.data.emv_application.pdol.data, long_pdol, sizeof(long_pdol));
        h.data.emv_application.pdol.size = sizeof(long_pdol);
        mock_push_response(gpo_resp, sizeof(gpo_resp));
        assert(emv_poller_get_processing_options(&h.poller) == EmvErrorNone);
        assert(g_last_tx[6] == sizeof(expected));
        assert(memcmp(&g_last_tx[7], expected, sizeof(expected)) == 0);
        assert(h.data.emv_application.afl.size == 4);
        harness_deinit(&h);
    }

    // PDOL requesting > 253 total bytes (would overflow dest->data or 0x02 + size) -> must reject, not furi_check
    {
        TestHarness h;
        harness_init(&h);
        const uint8_t overflow_pdol[] = {0xDF, 0x01, 0x7F, 0xDF, 0x02, 0x7F, 0xDF, 0x03, 0x10};
        memcpy(h.data.emv_application.pdol.data, overflow_pdol, sizeof(overflow_pdol));
        h.data.emv_application.pdol.size = sizeof(overflow_pdol);
        assert(emv_poller_get_processing_options(&h.poller) == EmvErrorProtocol);
        harness_deinit(&h);
    }

    // Truncated PDOL template -> must reject
    {
        TestHarness h;
        harness_init(&h);
        const uint8_t trunc_pdol[] = {0x9F, 0x66};
        memcpy(h.data.emv_application.pdol.data, trunc_pdol, sizeof(trunc_pdol));
        h.data.emv_application.pdol.size = sizeof(trunc_pdol);
        assert(emv_poller_get_processing_options(&h.poller) == EmvErrorProtocol);
        harness_deinit(&h);
    }
}

/* 7. Non-4-byte-aligned AFL & SFI=1 shift guard in emv_poller_read_afl */
static void test_afl_edge_cases(void) {
    TestHarness h;
    harness_init(&h);

    // 6-byte AFL (1 valid 4-byte entry with SFI=1 + 2 trailing stray bytes)
    const uint8_t afl_bytes[] = {0x08, 0x01, 0x01, 0x00, 0xAA, 0xBB};
    memcpy(h.data.emv_application.afl.data, afl_bytes, sizeof(afl_bytes));
    h.data.emv_application.afl.size = sizeof(afl_bytes);

    const uint8_t rec_resp[] = {0x70, 0x06, EMV_TAG_PAN, 0x04, 0x41, 0x11, 0x22, 0x33, 0x90, 0x00};
    mock_push_response(rec_resp, sizeof(rec_resp));
    uint16_t mask = 0;
    assert(emv_poller_read_afl(&h.poller, false, &mask) == EmvErrorNone);
    assert(h.data.emv_application.pan_len == 4);
    assert(mask == 0); // SFI=1 must not shift negatively into mask

    harness_deinit(&h);
}

/* 8. Log entry decoding (emv_decode_tl) bounds and >16 record cap */
static void test_log_entry_bounds(void) {
    // >16 records: must cap cleanly at 16 without furi_check panic
    {
        TestHarness h;
        harness_init(&h);
        h.data.emv_application.log_sfi = 0x0B;
        h.data.emv_application.log_records = 20;

        const uint8_t fmt_resp[] = {0x9F, 0x4F, 0x03, 0x9F, 0x36, 0x02, 0x90, 0x00};
        const uint8_t rec_resp[] = {0x00, 0x01, 0x90, 0x00};
        mock_push_response(fmt_resp, sizeof(fmt_resp));
        for(size_t i = 0; i < 16; i++) {
            mock_push_response(rec_resp, sizeof(rec_resp));
        }

        assert(emv_poller_read_log_entry(&h.poller) == EmvErrorNone);
        assert(h.data.emv_application.active_tr == 16);
        assert(h.data.emv_application.saving_trans_list == false);
        harness_deinit(&h);
    }

    // Oversized EMV_TAG_LOG_AMOUNT (9 bytes > sizeof(uint64_t)) in log format -> rejected
    {
        TestHarness h;
        harness_init(&h);
        h.data.emv_application.log_sfi = 0x0B;
        h.data.emv_application.log_records = 1;

        const uint8_t fmt_resp[] = {0x9F, 0x4F, 0x03, 0x9F, 0x02, 0x09, 0x90, 0x00};
        const uint8_t rec_resp[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 0x90, 0x00};
        mock_push_response(fmt_resp, sizeof(fmt_resp));
        mock_push_response(rec_resp, sizeof(rec_resp));

        assert(emv_poller_read_log_entry(&h.poller) == EmvErrorProtocol);
        assert(h.data.emv_application.active_tr == 0);
        harness_deinit(&h);
    }

    // Truncated log record shorter than log_fmt -> rejected
    {
        TestHarness h;
        harness_init(&h);
        h.data.emv_application.log_sfi = 0x0B;
        h.data.emv_application.log_records = 1;

        const uint8_t fmt_resp[] = {0x9F, 0x4F, 0x03, 0x9F, 0x02, 0x06, 0x90, 0x00};
        const uint8_t rec_resp[] = {0x01, 0x02, 0x03};
        mock_push_response(fmt_resp, sizeof(fmt_resp));
        mock_push_response(rec_resp, sizeof(rec_resp));

        assert(emv_poller_read_log_entry(&h.poller) == EmvErrorProtocol);
        harness_deinit(&h);
    }
}

int main(void) {
    test_poc_payloads();
    test_valid_emv_flows();
    test_header_and_length_bounds();
    test_recursion_depth();
    test_per_tag_bounds();
    test_pdol_bounds();
    test_afl_edge_cases();
    test_log_entry_bounds();
    printf("emv_tlv: all tests passed\n");
    return 0;
}
