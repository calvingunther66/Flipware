/* Host regression test for ISO 14443-3A poller cascade and UID bounds. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <furi.h>
#include <nfc/nfc.h>
#include <nfc/helpers/iso14443_crc.h>
#include <nfc/protocols/nfc_poller_base.h>
#include <nfc/protocols/iso14443_3a/iso14443_3a.h>
#include <nfc/protocols/iso14443_3a/iso14443_3a_poller.h>
#include <nfc/protocols/iso14443_3a/iso14443_3a_poller_i.h>

extern const NfcPollerBase nfc_poller_iso14443_3a;

/* ---- Minimal stubs for furi / iso14443_3a data / NFC transport ---- */

void furi_delay_ms(uint32_t milliseconds) {
    (void)milliseconds;
}

Iso14443_3aData* iso14443_3a_alloc(void) {
    return malloc(sizeof(Iso14443_3aData));
}

void iso14443_3a_free(Iso14443_3aData* data) {
    furi_check(data);
    free(data);
}

#define MAX_MOCK_CASCADES (8U)

typedef struct {
    uint8_t nfcid[4];
    uint8_t sak;
} MockCascadeStep;

struct Nfc {
    uint8_t atqa[2];
    MockCascadeStep steps[MAX_MOCK_CASCADES];
    size_t step_count;
    size_t sdd_calls;
    size_t sel_calls;
    size_t halt_calls;
    uint8_t last_sdd_sel_cmd;
};

void nfc_config(Nfc* instance, NfcMode mode, NfcTech tech) {
    (void)instance;
    (void)mode;
    (void)tech;
}

void nfc_set_guard_time_us(Nfc* instance, uint32_t guard_time_us) {
    (void)instance;
    (void)guard_time_us;
}

void nfc_set_fdt_poll_fc(Nfc* instance, uint32_t fdt_poll_fc) {
    (void)instance;
    (void)fdt_poll_fc;
}

void nfc_set_fdt_poll_poll_us(Nfc* instance, uint32_t fdt_poll_poll_us) {
    (void)instance;
    (void)fdt_poll_poll_us;
}

NfcError nfc_iso14443a_poller_trx_short_frame(
    Nfc* instance,
    NfcIso14443aShortFrame frame,
    BitBuffer* rx_buffer,
    uint32_t fwt) {
    (void)frame;
    (void)fwt;
    bit_buffer_copy_bytes(rx_buffer, instance->atqa, sizeof(instance->atqa));
    return NfcErrorNone;
}

NfcError nfc_iso14443a_poller_trx_sdd_frame(
    Nfc* instance,
    const BitBuffer* tx_buffer,
    BitBuffer* rx_buffer,
    uint32_t fwt) {
    (void)fwt;
    if(bit_buffer_get_size_bytes(tx_buffer) >= 1) {
        instance->last_sdd_sel_cmd = bit_buffer_get_byte(tx_buffer, 0);
    }
    if(instance->sdd_calls >= instance->step_count) {
        return NfcErrorTimeout;
    }
    const MockCascadeStep* step = &instance->steps[instance->sdd_calls++];
    uint8_t resp[5];
    memcpy(resp, step->nfcid, 4);
    resp[4] = resp[0] ^ resp[1] ^ resp[2] ^ resp[3];
    bit_buffer_copy_bytes(rx_buffer, resp, sizeof(resp));
    return NfcErrorNone;
}

NfcError
    nfc_poller_trx(Nfc* instance, const BitBuffer* tx_buffer, BitBuffer* rx_buffer, uint32_t fwt) {
    (void)fwt;
    /* Handle HALT frame (0x50 0x00 + 2-byte CRC) */
    if(bit_buffer_get_size_bytes(tx_buffer) == 4 && bit_buffer_get_byte(tx_buffer, 0) == 0x50 &&
       bit_buffer_get_byte(tx_buffer, 1) == 0x00) {
        instance->halt_calls++;
        return NfcErrorTimeout;
    }
    if(instance->sel_calls >= instance->step_count) {
        return NfcErrorTimeout;
    }
    const MockCascadeStep* step = &instance->steps[instance->sel_calls++];
    bit_buffer_copy_bytes(rx_buffer, &step->sak, 1);
    iso14443_crc_append(Iso14443CrcTypeA, rx_buffer);
    return NfcErrorNone;
}

NfcError nfc_iso14443a_poller_trx_custom_parity(
    Nfc* instance,
    const BitBuffer* tx_buffer,
    BitBuffer* rx_buffer,
    uint32_t fwt) {
    (void)instance;
    (void)tx_buffer;
    (void)rx_buffer;
    (void)fwt;
    return NfcErrorTimeout;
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

static void mock_nfc_init(Nfc* nfc, const uint8_t atqa[2]) {
    memset(nfc, 0, sizeof(*nfc));
    nfc->atqa[0] = atqa[0];
    nfc->atqa[1] = atqa[1];
}

static void
    mock_nfc_add_step(Nfc* nfc, uint8_t b0, uint8_t b1, uint8_t b2, uint8_t b3, uint8_t sak) {
    furi_check(nfc->step_count < MAX_MOCK_CASCADES);
    MockCascadeStep* step = &nfc->steps[nfc->step_count++];
    step->nfcid[0] = b0;
    step->nfcid[1] = b1;
    step->nfcid[2] = b2;
    step->nfcid[3] = b3;
    step->sak = sak;
}

static bool run_detect(Iso14443_3aPoller* poller) {
    NfcEvent nfc_event = {.type = NfcEventTypePollerReady};
    NfcGenericEvent generic_event = {
        .protocol = NfcProtocolInvalid,
        .instance = poller,
        .event_data = &nfc_event,
    };
    return nfc_poller_iso14443_3a.detect(generic_event, poller);
}

/* ---- Test cases ---- */

static void test_valid_4byte_uid(void) {
    Nfc nfc;
    const uint8_t atqa[2] = {0x04, 0x00};
    mock_nfc_init(&nfc, atqa);
    mock_nfc_add_step(&nfc, 0xDE, 0xAD, 0xBE, 0xEF, 0x08);

    Iso14443_3aPoller* poller = nfc_poller_iso14443_3a.alloc(&nfc);
    bool detected = run_detect(poller);
    const Iso14443_3aData* data = nfc_poller_iso14443_3a.get_data(poller);

    CHECK(detected == true, "4-byte UID should be detected");
    CHECK(data->uid_len == ISO14443_3A_UID_4_BYTES, "4-byte UID length");
    const uint8_t expected[4] = {0xDE, 0xAD, 0xBE, 0xEF};
    CHECK(memcmp(data->uid, expected, sizeof(expected)) == 0, "4-byte UID bytes match");
    CHECK(data->sak == 0x08, "4-byte UID SAK matches");
    CHECK(data->atqa[0] == 0x04 && data->atqa[1] == 0x00, "4-byte UID ATQA matches");
    CHECK(nfc.sdd_calls == 1 && nfc.sel_calls == 1, "4-byte UID uses 1 cascade");

    nfc_poller_iso14443_3a.free(poller);
}

static void test_valid_7byte_uid(void) {
    Nfc nfc;
    const uint8_t atqa[2] = {0x44, 0x00};
    mock_nfc_init(&nfc, atqa);
    mock_nfc_add_step(&nfc, 0x88, 0x04, 0x11, 0x22, 0x04);
    mock_nfc_add_step(&nfc, 0x33, 0x44, 0x55, 0x66, 0x20);

    Iso14443_3aPoller* poller = nfc_poller_iso14443_3a.alloc(&nfc);
    Iso14443_3aData out;
    memset(&out, 0xAA, sizeof(out));

    Iso14443_3aError err = iso14443_3a_poller_activate(poller, &out);
    CHECK(err == Iso14443_3aErrorNone, "7-byte UID activate succeeds");
    CHECK(out.uid_len == ISO14443_3A_UID_7_BYTES, "7-byte UID length");
    const uint8_t expected[7] = {0x04, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
    CHECK(memcmp(out.uid, expected, sizeof(expected)) == 0, "7-byte UID bytes match");
    CHECK(out.sak == 0x20, "7-byte UID SAK matches");
    CHECK(nfc.sdd_calls == 2 && nfc.sel_calls == 2, "7-byte UID uses 2 cascades");

    nfc_poller_iso14443_3a.free(poller);
}

static void test_valid_10byte_uid(void) {
    Nfc nfc;
    const uint8_t atqa[2] = {0x84, 0x00};
    mock_nfc_init(&nfc, atqa);
    mock_nfc_add_step(&nfc, 0x88, 0x01, 0x02, 0x03, 0x04);
    mock_nfc_add_step(&nfc, 0x88, 0x04, 0x05, 0x06, 0x04);
    mock_nfc_add_step(&nfc, 0x07, 0x08, 0x09, 0x0A, 0x28);

    Iso14443_3aPoller* poller = nfc_poller_iso14443_3a.alloc(&nfc);
    Iso14443_3aData out;
    memset(&out, 0xAA, sizeof(out));

    Iso14443_3aError err = iso14443_3a_poller_activate(poller, &out);
    CHECK(err == Iso14443_3aErrorNone, "10-byte UID activate succeeds");
    CHECK(out.uid_len == ISO14443_3A_UID_10_BYTES, "10-byte UID length");
    const uint8_t expected[10] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A};
    CHECK(memcmp(out.uid, expected, sizeof(expected)) == 0, "10-byte UID bytes match");
    CHECK(out.sak == 0x28, "10-byte UID SAK matches");
    CHECK(nfc.sdd_calls == 3 && nfc.sel_calls == 3, "10-byte UID uses 3 cascades");

    nfc_poller_iso14443_3a.free(poller);
}

static void test_malformed_3_cascade_0x88_rejected(void) {
    Nfc nfc;
    const uint8_t atqa[2] = {0x84, 0x00};
    mock_nfc_init(&nfc, atqa);
    mock_nfc_add_step(&nfc, 0x88, 0x11, 0x12, 0x13, 0x04);
    mock_nfc_add_step(&nfc, 0x88, 0x21, 0x22, 0x23, 0x04);
    /* Cascade level 2 (3rd cascade) illegally returns 0x88 */
    mock_nfc_add_step(&nfc, 0x88, 0x31, 0x32, 0x33, 0x04);
    mock_nfc_add_step(&nfc, 0x41, 0x42, 0x43, 0x44, 0x20);

    Iso14443_3aPoller* poller = nfc_poller_iso14443_3a.alloc(&nfc);
    Iso14443_3aData sentinel;
    memset(&sentinel, 0x5A, sizeof(sentinel));
    Iso14443_3aData out = sentinel;

    Iso14443_3aError err = iso14443_3a_poller_activate(poller, &out);
    const Iso14443_3aData* data = nfc_poller_iso14443_3a.get_data(poller);

    CHECK(err == Iso14443_3aErrorColResFailed, "3-cascade 0x88 returns ColResFailed");
    CHECK(memcmp(&out, &sentinel, sizeof(out)) == 0, "output data untouched on failure");
    CHECK(data->uid_len <= ISO14443_3A_MAX_UID_SIZE, "internal uid_len stays within bounds");
    CHECK(data->uid_len == 6, "3-cascade 0x88 rejected before copying 3rd cascade");
    CHECK(nfc.sdd_calls == 3, "no 4th cascade SDD frame is ever transmitted");

    nfc_poller_iso14443_3a.free(poller);
}

static void test_malformed_5_cascade_overflow_detect(void) {
    /* Reproduces the exact ASan/UBSan heap-buffer-overflow sequence:
     * 3 cascades of 0x88, 4th cascade with {0x88, 0x11, 0x20, 0x33},
     * 5th non-cascade {0x01, 0x02, 0x03, 0x04}. */
    Nfc nfc;
    const uint8_t atqa[2] = {0x44, 0x00};
    mock_nfc_init(&nfc, atqa);
    mock_nfc_add_step(&nfc, 0x88, 0xA1, 0xA2, 0xA3, 0x04);
    mock_nfc_add_step(&nfc, 0x88, 0xB1, 0xB2, 0xB3, 0x04);
    mock_nfc_add_step(&nfc, 0x88, 0xC1, 0xC2, 0xC3, 0x04);
    mock_nfc_add_step(&nfc, 0x88, 0x11, 0x20, 0x33, 0x04);
    mock_nfc_add_step(&nfc, 0x01, 0x02, 0x03, 0x04, 0x20);

    Iso14443_3aPoller* poller = nfc_poller_iso14443_3a.alloc(&nfc);
    bool detected = run_detect(poller);
    const Iso14443_3aData* data = nfc_poller_iso14443_3a.get_data(poller);

    CHECK(detected == false, "malformed 5-cascade sequence must not be detected");
    CHECK(data->uid_len <= ISO14443_3A_MAX_UID_SIZE, "uid_len bounded after detect failure");
    CHECK(nfc.sdd_calls == 3, "stopped at cascade level 2 without sending 4th cascade");

    /* Subsequent activation on a valid tag resets state and succeeds */
    const uint8_t valid_atqa[2] = {0x04, 0x00};
    mock_nfc_init(&nfc, valid_atqa);
    mock_nfc_add_step(&nfc, 0x12, 0x34, 0x56, 0x78, 0x08);
    Iso14443_3aData out;
    memset(&out, 0, sizeof(out));
    Iso14443_3aError err = iso14443_3a_poller_activate(poller, &out);
    CHECK(err == Iso14443_3aErrorNone, "recovery activation after failure succeeds");
    CHECK(out.uid_len == ISO14443_3A_UID_4_BYTES, "recovery activation UID length is 4");
    const uint8_t expected[4] = {0x12, 0x34, 0x56, 0x78};
    CHECK(memcmp(out.uid, expected, sizeof(expected)) == 0, "recovery activation UID matches");

    nfc_poller_iso14443_3a.free(poller);
}

int main(void) {
    test_valid_4byte_uid();
    test_valid_7byte_uid();
    test_valid_10byte_uid();
    test_malformed_3_cascade_0x88_rejected();
    test_malformed_5_cascade_overflow_detect();

    if(failures != 0) {
        fprintf(stderr, "nfc_iso14443_3a_poller: %d failure(s)\n", failures);
        return 1;
    }
    printf("nfc_iso14443_3a_poller: all tests passed\n");
    return 0;
}
