#include <assert.h>
#include <stdio.h>
#include <string.h>

#include <furi.h>
#include <nfc/nfc.h>
#include <nfc/helpers/iso14443_crc.h>
#include <nfc/protocols/nfc_listener_base.h>
#include <nfc/protocols/iso14443_3a/iso14443_3a.h>
#include <nfc/protocols/iso14443_3a/iso14443_3a_listener_i.h>
#include <nfc/protocols/iso14443_4a/iso14443_4a.h>
#include <nfc/protocols/iso14443_4a/iso14443_4a_listener_i.h>
#include <nfc/protocols/mf_classic/mf_classic.h>
#include <nfc/protocols/mf_classic/mf_classic_listener_i.h>
#include <nfc/protocols/mf_ultralight/mf_ultralight.h>
#include <nfc/protocols/mf_ultralight/mf_ultralight_listener_i.h>

/* --- Minimal Nfc transport mock capturing col_res_data and listener TX --- */
struct Nfc {
    int dummy;
};

static uint8_t last_uid[10];
static uint8_t last_uid_len = 0;
static uint8_t last_atqa[2];
static uint8_t last_sak = 0;
static uint8_t last_sak_cl1 = 0;
static int set_col_res_calls = 0;
static int set_col_res_ex_calls = 0;

static uint8_t last_tx[258];
static size_t last_tx_bits = 0;
static int tx_calls = 0;

static void reset_nfc_mock(void) {
    memset(last_uid, 0, sizeof(last_uid));
    last_uid_len = 0;
    memset(last_atqa, 0, sizeof(last_atqa));
    last_sak = 0;
    last_sak_cl1 = 0;
    set_col_res_calls = 0;
    set_col_res_ex_calls = 0;
    memset(last_tx, 0, sizeof(last_tx));
    last_tx_bits = 0;
    tx_calls = 0;
}

void nfc_set_fdt_listen_fc(Nfc* instance, uint32_t fdt_listen_fc) {
    (void)instance;
    (void)fdt_listen_fc;
}

void nfc_config(Nfc* instance, NfcMode mode, NfcTech tech) {
    (void)instance;
    (void)mode;
    (void)tech;
}

NfcError nfc_iso14443a_listener_set_col_res_data_ex(
    Nfc* instance,
    uint8_t* uid,
    uint8_t uid_len,
    uint8_t* atqa,
    uint8_t sak,
    uint8_t sak_cl1) {
    (void)instance;
    memcpy(last_uid, uid, uid_len);
    last_uid_len = uid_len;
    memcpy(last_atqa, atqa, 2);
    last_sak = sak;
    last_sak_cl1 = sak_cl1;
    set_col_res_ex_calls++;
    return NfcErrorNone;
}

NfcError nfc_iso14443a_listener_set_col_res_data(
    Nfc* instance,
    uint8_t* uid,
    uint8_t uid_len,
    uint8_t* atqa,
    uint8_t sak) {
    set_col_res_calls++;
    return nfc_iso14443a_listener_set_col_res_data_ex(instance, uid, uid_len, atqa, sak, 0x04);
}

NfcError nfc_listener_tx(Nfc* instance, const BitBuffer* tx_buffer) {
    (void)instance;
    last_tx_bits = bit_buffer_get_size(tx_buffer);
    size_t bytes = (last_tx_bits + 7) / 8;
    assert(bytes <= sizeof(last_tx));
    memcpy(last_tx, bit_buffer_get_data(tx_buffer), bytes);
    tx_calls++;
    return NfcErrorNone;
}

NfcError nfc_iso14443a_listener_tx_custom_parity(Nfc* instance, const BitBuffer* tx_buffer) {
    return nfc_listener_tx(instance, tx_buffer);
}

size_t memmgr_heap_get_max_free_block(void) {
    return 4096;
}
void* file_stream_alloc(void* storage) {
    (void)storage;
    return NULL;
}
bool file_stream_open(void* stream, const char* path, int access, int mode) {
    (void)stream;
    (void)path;
    (void)access;
    (void)mode;
    return false;
}
bool file_stream_close(void* stream) {
    (void)stream;
    return false;
}
void* buffered_file_stream_alloc(void* storage) {
    (void)storage;
    return NULL;
}
bool buffered_file_stream_open(void* stream, const char* path, int access, int mode) {
    (void)stream;
    (void)path;
    (void)access;
    (void)mode;
    return false;
}
bool buffered_file_stream_close(void* stream) {
    (void)stream;
    return false;
}

extern const NfcListenerBase nfc_listener_iso14443_3a;
extern const NfcListenerBase nfc_listener_iso14443_4a;
extern const NfcListenerBase mf_classic_listener;
extern const NfcListenerBase mf_ultralight_listener;

static int iso3a_halted_events = 0;
static int iso3a_field_off_events = 0;
static NfcCommand iso3a_test_cb(NfcGenericEvent event, void* context) {
    (void)context;
    Iso14443_3aListenerEvent* ev = event.event_data;
    if(ev->type == Iso14443_3aListenerEventTypeHalted) iso3a_halted_events++;
    if(ev->type == Iso14443_3aListenerEventTypeFieldOff) iso3a_field_off_events++;
    return NfcCommandContinue;
}

static void test_iso14443_3a_listener_halt(void) {
    Nfc nfc = {};
    Iso14443_3aData data = {
        .uid = {0x04, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66},
        .uid_len = 7,
        .atqa = {0x44, 0x00},
        .sak = 0x00,
    };

    reset_nfc_mock();
    iso3a_halted_events = 0;
    iso3a_field_off_events = 0;

    Iso14443_3aListener* listener = nfc_listener_iso14443_3a.alloc(&nfc, &data);
    nfc_listener_iso14443_3a.set_callback(listener, iso3a_test_cb, NULL);

    /* 7-byte 3A listener uses default CL1 SAK 0x04 */
    assert(set_col_res_calls == 1);
    assert(last_sak_cl1 == 0x04);

    /* Send HLTA (0x50 0x00 + valid ISO14443-A CRC) */
    BitBuffer* rx = bit_buffer_alloc(16);
    const uint8_t hlta[2] = {0x50, 0x00};
    bit_buffer_copy_bytes(rx, hlta, sizeof(hlta));
    iso14443_crc_append(Iso14443CrcTypeA, rx);

    NfcEvent ev = {.type = NfcEventTypeRxEnd, .data = {.buffer = rx}};
    NfcGenericEvent gev = {.protocol = NfcProtocolInvalid, .instance = &nfc, .event_data = &ev};

    assert(nfc_listener_iso14443_3a.run(gev, listener) == NfcCommandHalt);
    assert(iso3a_halted_events == 1);

    /* FieldOff still returns NfcCommandSleep */
    ev.type = NfcEventTypeFieldOff;
    assert(nfc_listener_iso14443_3a.run(gev, listener) == NfcCommandSleep);
    assert(iso3a_field_off_events == 1);

    bit_buffer_free(rx);
    nfc_listener_iso14443_3a.free(listener);
}

static int iso4a_halted_events = 0;
static NfcCommand iso4a_test_cb(NfcGenericEvent event, void* context) {
    (void)context;
    Iso14443_4aListenerEvent* ev = event.event_data;
    if(ev->type == Iso14443_4aListenerEventTypeHalted) iso4a_halted_events++;
    return NfcCommandContinue;
}

static void test_iso14443_4a_desfire_cl1_sak_and_deselect(void) {
    Nfc nfc = {};
    Iso14443_4aData* data = iso14443_4a_alloc();
    uint8_t uid7[7] = {0x04, 0x52, 0x67, 0x22, 0x39, 0x5A, 0x80};
    uint8_t atqa[2] = {0x44, 0x03};
    iso14443_3a_set_uid(data->iso14443_3a_data, uid7, 7);
    iso14443_3a_set_atqa(data->iso14443_3a_data, atqa);
    iso14443_3a_set_sak(data->iso14443_3a_data, 0x20);
    data->ats_data.tl = 0x06;
    data->ats_data.t0 = 0x75;
    data->ats_data.ta_1 = 0x77;
    data->ats_data.tb_1 = 0x81;
    data->ats_data.tc_1 = 0x02;

    reset_nfc_mock();
    iso4a_halted_events = 0;

    Iso14443_3aListener* l3a = nfc_listener_iso14443_3a.alloc(&nfc, data->iso14443_3a_data);
    Iso14443_4aListener* l4a = nfc_listener_iso14443_4a.alloc(l3a, data);
    nfc_listener_iso14443_3a.set_callback(l3a, nfc_listener_iso14443_4a.run, l4a);
    nfc_listener_iso14443_4a.set_callback(l4a, iso4a_test_cb, NULL);

    /* 7-byte DESFire/4A listener configures genuine-NXP CL1 SAK 0x24 and final SAK 0x20 */
    assert(set_col_res_ex_calls == 2);
    assert(last_sak_cl1 == 0x24);
    assert(last_sak == 0x20);

    BitBuffer* rx = bit_buffer_alloc(32);

    /* Step 1: RATS (0xE0 0x80 + CRC) -> sends ATS */
    const uint8_t rats[2] = {0xE0, 0x80};
    bit_buffer_copy_bytes(rx, rats, sizeof(rats));
    iso14443_crc_append(Iso14443CrcTypeA, rx);
    NfcEvent ev = {.type = NfcEventTypeRxEnd, .data = {.buffer = rx}};
    NfcGenericEvent gev = {.protocol = NfcProtocolInvalid, .instance = &nfc, .event_data = &ev};

    tx_calls = 0;
    assert(nfc_listener_iso14443_3a.run(gev, l3a) == NfcCommandContinue);
    assert(tx_calls == 1);
    assert(last_tx[0] == 0x06); /* ATS TL */

    /* Step 2: S(DESELECT) (0xC2 + CRC) -> sends 0xC2 + CRC, resets state, returns NfcCommandHalt */
    const uint8_t deselect[1] = {0xC2};
    bit_buffer_copy_bytes(rx, deselect, sizeof(deselect));
    iso14443_crc_append(Iso14443CrcTypeA, rx);

    tx_calls = 0;
    assert(nfc_listener_iso14443_3a.run(gev, l3a) == NfcCommandHalt);
    assert(tx_calls == 1);
    assert(last_tx[0] == 0xC2);
    assert(iso4a_halted_events == 1);

    /* Step 3: Subsequent RATS after WUPA (NO FieldOff!) -> re-activates and sends ATS cleanly */
    bit_buffer_copy_bytes(rx, rats, sizeof(rats));
    iso14443_crc_append(Iso14443CrcTypeA, rx);

    tx_calls = 0;
    assert(nfc_listener_iso14443_3a.run(gev, l3a) == NfcCommandContinue);
    assert(tx_calls == 1);
    assert(last_tx[0] == 0x06); /* ATS TL again! */

    /* Step 4: HLTA while active -> resets 4A state, notifies Halted, returns NfcCommandHalt */
    const uint8_t hlta[2] = {0x50, 0x00};
    bit_buffer_copy_bytes(rx, hlta, sizeof(hlta));
    iso14443_crc_append(Iso14443CrcTypeA, rx);
    assert(nfc_listener_iso14443_3a.run(gev, l3a) == NfcCommandHalt);
    assert(iso4a_halted_events == 2);

    /* Step 5: Subsequent RATS after HLTA + WUPA -> sends ATS cleanly again */
    bit_buffer_copy_bytes(rx, rats, sizeof(rats));
    iso14443_crc_append(Iso14443CrcTypeA, rx);
    tx_calls = 0;
    assert(nfc_listener_iso14443_3a.run(gev, l3a) == NfcCommandContinue);
    assert(tx_calls == 1);
    assert(last_tx[0] == 0x06);

    bit_buffer_free(rx);
    nfc_listener_iso14443_4a.free(l4a);
    nfc_listener_iso14443_3a.free(l3a);
    iso14443_4a_free(data);

    /* 4-byte UID ISO14443-4A must NOT override CL1 SAK */
    Iso14443_4aData* data4 = iso14443_4a_alloc();
    uint8_t uid4[4] = {0x12, 0x34, 0x56, 0x78};
    iso14443_3a_set_uid(data4->iso14443_3a_data, uid4, 4);
    iso14443_3a_set_atqa(data4->iso14443_3a_data, atqa);
    iso14443_3a_set_sak(data4->iso14443_3a_data, 0x20);
    reset_nfc_mock();

    l3a = nfc_listener_iso14443_3a.alloc(&nfc, data4->iso14443_3a_data);
    l4a = nfc_listener_iso14443_4a.alloc(l3a, data4);
    assert(set_col_res_ex_calls == 1); /* Only initial 3A alloc call */
    assert(last_uid_len == 4);

    nfc_listener_iso14443_4a.free(l4a);
    nfc_listener_iso14443_3a.free(l3a);
    iso14443_4a_free(data4);
}

static void test_mf_classic_listener_halt(void) {
    Nfc nfc = {};
    MfClassicData* data = mf_classic_alloc();
    data->type = MfClassicType1k;
    uint8_t uid4[4] = {0x12, 0x34, 0x56, 0x78};
    uint8_t atqa[2] = {0x04, 0x00};
    iso14443_3a_set_uid(data->iso14443_3a_data, uid4, 4);
    iso14443_3a_set_atqa(data->iso14443_3a_data, atqa);
    iso14443_3a_set_sak(data->iso14443_3a_data, 0x08);

    reset_nfc_mock();
    Iso14443_3aListener* l3a = nfc_listener_iso14443_3a.alloc(&nfc, data->iso14443_3a_data);
    MfClassicListener* mfc = mf_classic_listener.alloc(l3a, data);
    nfc_listener_iso14443_3a.set_callback(l3a, mf_classic_listener.run, mfc);

    BitBuffer* rx = bit_buffer_alloc(32);

    /* 1. Unknown command -> NACK, back to IDLE (still answers REQA) */
    const uint8_t bad_cmd[2] = {0x99, 0x00};
    bit_buffer_copy_bytes(rx, bad_cmd, sizeof(bad_cmd));
    iso14443_crc_append(Iso14443CrcTypeA, rx);
    NfcEvent ev = {.type = NfcEventTypeRxEnd, .data = {.buffer = rx}};
    NfcGenericEvent gev = {.protocol = NfcProtocolInvalid, .instance = &nfc, .event_data = &ev};

    tx_calls = 0;
    assert(nfc_listener_iso14443_3a.run(gev, l3a) == NfcCommandSleep);
    assert(tx_calls == 1); /* 4-bit NACK sent */
    assert(last_tx_bits == 4);

    /* 2. Auth failure (AUTH_A block 0, then wrong Nr/Ar) -> back to IDLE */
    const uint8_t auth_a[2] = {0x60, 0x00};
    bit_buffer_copy_bytes(rx, auth_a, sizeof(auth_a));
    iso14443_crc_append(Iso14443CrcTypeA, rx);
    assert(nfc_listener_iso14443_3a.run(gev, l3a) == NfcCommandContinue);

    const uint8_t wrong_nr_ar[8] = {0x00, 0x01, 0x02, 0x03, 0xFF, 0xFF, 0xFF, 0xFF};
    bit_buffer_copy_bytes(rx, wrong_nr_ar, sizeof(wrong_nr_ar));
    assert(nfc_listener_iso14443_3a.run(gev, l3a) == NfcCommandSleep);

    /* 3. HALT handled by MfClassic handler (15-bit HALT quirk -> MfClassicListenerCommandHalt -> NfcCommandHalt) */
    const uint8_t halt15[2] = {0x50, 0x00};
    bit_buffer_copy_bits(rx, halt15, 15);
    assert(nfc_listener_iso14443_3a.run(gev, l3a) == NfcCommandHalt);

    /* 4. FieldOff -> NfcCommandSleep */
    ev.type = NfcEventTypeFieldOff;
    assert(nfc_listener_iso14443_3a.run(gev, l3a) == NfcCommandSleep);

    bit_buffer_free(rx);
    mf_classic_listener.free(mfc);
    nfc_listener_iso14443_3a.free(l3a);
    mf_classic_free(data);
}

static void test_mf_ultralight_listener_halt(void) {
    Nfc nfc = {};
    MfUltralightData* data = mf_ultralight_alloc();
    data->type = MfUltralightTypeNTAG213;
    uint8_t uid7[7] = {0x04, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF};
    uint8_t atqa[2] = {0x44, 0x00};
    iso14443_3a_set_uid(data->iso14443_3a_data, uid7, 7);
    iso14443_3a_set_atqa(data->iso14443_3a_data, atqa);
    iso14443_3a_set_sak(data->iso14443_3a_data, 0x00);

    reset_nfc_mock();
    Iso14443_3aListener* l3a = nfc_listener_iso14443_3a.alloc(&nfc, data->iso14443_3a_data);
    MfUltralightListener* mfu = mf_ultralight_listener.alloc(l3a, data);
    nfc_listener_iso14443_3a.set_callback(l3a, mf_ultralight_listener.run, mfu);

    /* 7-byte MIFARE Ultralight preserves CL1 SAK 0x04 */
    assert(set_col_res_calls == 1);
    assert(last_sak_cl1 == 0x04);

    BitBuffer* rx = bit_buffer_alloc(32);

    /* 1. Unsupported command (triggers NACK/not found) -> back to IDLE */
    const uint8_t bad_cmd[2] = {0x99, 0x00};
    bit_buffer_copy_bytes(rx, bad_cmd, sizeof(bad_cmd));
    iso14443_crc_append(Iso14443CrcTypeA, rx);
    NfcEvent ev = {.type = NfcEventTypeRxEnd, .data = {.buffer = rx}};
    NfcGenericEvent gev = {.protocol = NfcProtocolInvalid, .instance = &nfc, .event_data = &ev};
    assert(nfc_listener_iso14443_3a.run(gev, l3a) == NfcCommandSleep);

    /* 2. Invalid CRC frame (ReceivedData) -> back to IDLE */
    const uint8_t bad_crc[4] = {0x30, 0x00, 0x00, 0x00};
    bit_buffer_copy_bytes(rx, bad_crc, sizeof(bad_crc));
    assert(nfc_listener_iso14443_3a.run(gev, l3a) == NfcCommandSleep);

    /* 3. Direct Halted event to mf_ultralight_listener_run -> NfcCommandHalt */
    Iso14443_3aListenerEventData ev3_data = {.buffer = rx};
    Iso14443_3aListenerEvent ev3 = {
        .type = Iso14443_3aListenerEventTypeHalted,
        .data = &ev3_data,
    };
    NfcGenericEvent gev3 = {
        .protocol = NfcProtocolIso14443_3a,
        .instance = l3a,
        .event_data = &ev3,
    };
    assert(mf_ultralight_listener.run(gev3, mfu) == NfcCommandHalt);

    /* 4. Direct FieldOff event to mf_ultralight_listener_run -> NfcCommandSleep */
    ev3.type = Iso14443_3aListenerEventTypeFieldOff;
    assert(mf_ultralight_listener.run(gev3, mfu) == NfcCommandSleep);

    bit_buffer_free(rx);
    mf_ultralight_listener.free(mfu);
    nfc_listener_iso14443_3a.free(l3a);
    mf_ultralight_free(data);
}

static void test_iso14443_3a_listener_256b_crc_and_fast_read(void) {
    Nfc nfc = {};
    MfUltralightData* data = mf_ultralight_alloc();
    data->type = MfUltralightTypeNTAG215;
    data->pages_total = 135;
    data->pages_read = 135;
    uint8_t uid7[7] = {0x04, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF};
    uint8_t atqa[2] = {0x44, 0x00};
    iso14443_3a_set_uid(data->iso14443_3a_data, uid7, 7);
    iso14443_3a_set_atqa(data->iso14443_3a_data, atqa);
    iso14443_3a_set_sak(data->iso14443_3a_data, 0x00);

    for(size_t p = 0; p < 64; p++) {
        data->page[p].data[0] = (uint8_t)p;
        data->page[p].data[1] = (uint8_t)(p ^ 0x55U);
        data->page[p].data[2] = (uint8_t)(p + 1U);
        data->page[p].data[3] = (uint8_t)(0xFFU - p);
    }

    reset_nfc_mock();
    Iso14443_3aListener* l3a = nfc_listener_iso14443_3a.alloc(&nfc, data->iso14443_3a_data);
    MfUltralightListener* mfu = mf_ultralight_listener.alloc(l3a, data);
    nfc_listener_iso14443_3a.set_callback(l3a, mf_ultralight_listener.run, mfu);

    /* 1. Direct 256-byte payload + 2-byte CRC succeeds and transmits 258 bytes */
    BitBuffer* payload = bit_buffer_alloc(260);
    uint8_t buf256[256];
    for(size_t i = 0; i < sizeof(buf256); i++) {
        buf256[i] = (uint8_t)(i ^ 0xA5U);
    }
    bit_buffer_copy_bytes(payload, buf256, sizeof(buf256));
    assert(iso14443_3a_listener_send_standard_frame(l3a, payload) == Iso14443_3aErrorNone);
    assert(tx_calls == 1);
    assert(last_tx_bits == 258U * 8U);
    assert(memcmp(last_tx, buf256, sizeof(buf256)) == 0);
    BitBuffer* check = bit_buffer_alloc(258);
    bit_buffer_copy_bytes(check, last_tx, 258);
    assert(iso14443_crc_check(Iso14443CrcTypeA, check));

    /* 2. 257-byte payload + 2-byte CRC exceeds 258-byte buffer -> BufferOverflow without TX */
    uint8_t buf257[257];
    memset(buf257, 0x33, sizeof(buf257));
    bit_buffer_copy_bytes(payload, buf257, sizeof(buf257));
    assert(
        iso14443_3a_listener_send_standard_frame(l3a, payload) == Iso14443_3aErrorBufferOverflow);
    assert(tx_calls == 1);

    /* 3. 64-page MIFARE Ultralight FAST_READ (pages 0..63 -> 256 payload + 2 CRC = 258 bytes) */
    reset_nfc_mock();
    BitBuffer* rx = bit_buffer_alloc(16);
    const uint8_t fast_read_cmd[3] = {0x3A, 0x00, 0x3F};
    bit_buffer_copy_bytes(rx, fast_read_cmd, sizeof(fast_read_cmd));
    iso14443_crc_append(Iso14443CrcTypeA, rx);
    NfcEvent ev = {.type = NfcEventTypeRxEnd, .data = {.buffer = rx}};
    NfcGenericEvent gev = {.protocol = NfcProtocolInvalid, .instance = &nfc, .event_data = &ev};
    assert(nfc_listener_iso14443_3a.run(gev, l3a) == NfcCommandContinue);
    assert(tx_calls == 1);
    assert(last_tx_bits == 258U * 8U);
    bit_buffer_copy_bytes(check, last_tx, 258);
    assert(iso14443_crc_check(Iso14443CrcTypeA, check));
    for(size_t p = 0; p < 64; p++) {
        assert(memcmp(&last_tx[p * 4], data->page[p].data, 4) == 0);
    }

    bit_buffer_free(rx);
    bit_buffer_free(check);
    bit_buffer_free(payload);
    mf_ultralight_listener.free(mfu);
    nfc_listener_iso14443_3a.free(l3a);
    mf_ultralight_free(data);
}

int main(void) {
    test_iso14443_3a_listener_halt();
    test_iso14443_4a_desfire_cl1_sak_and_deselect();
    test_mf_classic_listener_halt();
    test_mf_ultralight_listener_halt();
    test_iso14443_3a_listener_256b_crc_and_fast_read();
    printf("PASS: test_listeners\n");
    return 0;
}
