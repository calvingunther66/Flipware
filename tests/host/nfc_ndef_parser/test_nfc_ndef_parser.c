#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <furi.h>
#include <flipper_application.h>
#include <nfc/nfc.h>
#include <nfc/nfc_device.h>
#include <nfc/protocols/mf_ultralight/mf_ultralight.h>
#include <applications/main/nfc/plugins/supported_cards/nfc_supported_card_plugin.h>

extern const FlipperAppPluginDescriptor* ndef_plugin_ep(void);

struct NfcDevice {
    MfUltralightData ul;
    const char* name;
};

const void* nfc_device_get_data(const NfcDevice* instance, NfcProtocol protocol) {
    assert(instance);
    assert(protocol == NfcProtocolMfUltralight);
    return &instance->ul;
}

const char* nfc_device_get_name(const NfcDevice* instance, NfcDeviceNameType name_type) {
    (void)name_type;
    return instance->name ? instance->name : "NTAG";
}

uint16_t mf_ultralight_get_pages_total(MfUltralightType type) {
    switch(type) {
    case MfUltralightTypeNTAG213:
        return 45;
    case MfUltralightTypeNTAG215:
        return 135;
    case MfUltralightTypeNTAG216:
        return 231;
    default:
        return 45;
    }
}

static void init_ul_device(
    NfcDevice* dev,
    MfUltralightType type,
    uint8_t cc_size_div8,
    const uint8_t* ndef_msg,
    size_t ndef_msg_len) {
    memset(dev, 0, sizeof(*dev));
    dev->ul.type = type;
    dev->name = (type == MfUltralightTypeNTAG216) ? "NTAG216" : "NTAG213";

    // Capability Container in page 3
    dev->ul.page[3].data[0] = 0xE1;
    dev->ul.page[3].data[1] = 0x10;
    dev->ul.page[3].data[2] = cc_size_div8;
    dev->ul.page[3].data[3] = 0x00;

    uint8_t* user = &dev->ul.page[4].data[0];
    size_t max_user = (size_t)cc_size_div8 * 8U;
    size_t off = 0;

    user[off++] = 0x03; // NdefTlvNdefMessage
    if(ndef_msg_len < 0xFF) {
        user[off++] = (uint8_t)ndef_msg_len;
    } else {
        user[off++] = 0xFF;
        user[off++] = (uint8_t)((ndef_msg_len >> 8) & 0xFF);
        user[off++] = (uint8_t)(ndef_msg_len & 0xFF);
    }

    assert(off + ndef_msg_len + 1 <= max_user);
    memcpy(user + off, ndef_msg, ndef_msg_len);
    off += ndef_msg_len;
    user[off++] = 0xFE; // NdefTlvTerminator
}

static bool run_ul_parse(const NfcDevice* dev, FuriString* out) {
    const FlipperAppPluginDescriptor* desc = ndef_plugin_ep();
    assert(desc != NULL);
    const NfcSupportedCardsPlugin* plugin = (const NfcSupportedCardsPlugin*)desc->entry_point;
    assert(plugin != NULL && plugin->parse != NULL);
    furi_string_reset(out);
    return plugin->parse(dev, out);
}

static size_t append_short_record(
    uint8_t* buf,
    size_t cap,
    size_t off,
    uint8_t flags_tnf,
    const char* type,
    uint8_t type_len,
    const uint8_t* payload,
    uint8_t payload_len) {
    assert(off + 3U + type_len + payload_len <= cap);
    buf[off++] = flags_tnf;
    buf[off++] = type_len;
    buf[off++] = payload_len;
    if(type_len > 0) {
        memcpy(buf + off, type, type_len);
        off += type_len;
    }
    if(payload_len > 0) {
        memcpy(buf + off, payload, payload_len);
        off += payload_len;
    }
    return off;
}

/* Case 1: NTAG213 (144B) with 44 nested D1 00 <len> records.
 * Before fix: empty type matched "Sp" via strncmp("Sp", type, 0) == 0, recursing 44 levels
 * (~12536 stack bytes). After fix: type_len == 0 falls through to "Unknown" with depth == 0. */
static void test_empty_type_nested_ntag213(void) {
    uint8_t msg[136];
    const size_t levels = 44;
    // Innermost record: D1 00 01 41 (4 bytes); each outer level adds 3 bytes (D1 00 <len>)
    size_t total_len = 4 + (levels - 1) * 3;
    assert(total_len <= sizeof(msg));

    size_t off = 0;
    for(size_t i = 0; i < levels - 1; i++) {
        size_t inner_len = total_len - off - 3;
        assert(inner_len <= 0xFF);
        msg[off++] = 0xD1; // MB | ME | SR | Well-Known
        msg[off++] = 0x00; // type_len = 0
        msg[off++] = (uint8_t)inner_len;
    }
    msg[off++] = 0xD1;
    msg[off++] = 0x00;
    msg[off++] = 0x01;
    msg[off++] = 'A';
    assert(off == total_len);

    NfcDevice dev;
    init_ul_device(&dev, MfUltralightTypeNTAG213, 0x12, msg, total_len);

    FuriString* out = furi_string_alloc();
    bool ok = run_ul_parse(&dev, out);
    const char* s = furi_string_get_cstr(out);
    assert(ok);
    assert(strstr(s, "Unknown\n") != NULL);
    assert(strstr(s, "Well-known Type: \n") != NULL);
    assert(strstr(s, "SmartPoster") == NULL);
    furi_string_free(out);
}

/* Case 2: NTAG216 (872B user area) with 120 nested D1 02 <len> 'S' 'p' records.
 * Before fix: recursed 120 levels (~33208 stack bytes).
 * After fix: rejected cleanly at NDEF_MAX_SMART_POSTER_DEPTH (1). */
static void test_deep_smartposter_ntag216(void) {
    uint8_t cur[860];
    uint8_t next[860];

    // Innermost record: valid URI "U" -> https://a (6 bytes)
    const uint8_t uri_payload[] = {0x04, 'a'};
    size_t cur_len =
        append_short_record(cur, sizeof(cur), 0, 0xD1, "U", 1, uri_payload, sizeof(uri_payload));

    const size_t levels = 120;
    for(size_t i = 0; i < levels; i++) {
        size_t off = 0;
        if(cur_len <= 0xFF) {
            assert(5 + cur_len <= sizeof(next));
            next[off++] = 0xD1; // MB | ME | SR | Well-Known
            next[off++] = 0x02; // type_len = 2
            next[off++] = (uint8_t)cur_len;
        } else {
            assert(8 + cur_len <= sizeof(next));
            next[off++] = 0xC1; // MB | ME | Well-Known (4-byte payload length)
            next[off++] = 0x02; // type_len = 2
            next[off++] = (uint8_t)((cur_len >> 24) & 0xFF);
            next[off++] = (uint8_t)((cur_len >> 16) & 0xFF);
            next[off++] = (uint8_t)((cur_len >> 8) & 0xFF);
            next[off++] = (uint8_t)(cur_len & 0xFF);
        }
        next[off++] = 'S';
        next[off++] = 'p';
        memcpy(next + off, cur, cur_len);
        off += cur_len;

        memcpy(cur, next, off);
        cur_len = off;
    }

    NfcDevice dev;
    init_ul_device(&dev, MfUltralightTypeNTAG216, 0x6D, cur, cur_len);

    FuriString* out = furi_string_alloc();
    bool ok = run_ul_parse(&dev, out);
    assert(!ok);
    assert(furi_string_empty(out));
    furi_string_free(out);
}

/* Case 3: Depth-2 nested SmartPoster (Sp -> Sp -> U) must be rejected. */
static void test_nested_smartposter_depth_2(void) {
    uint8_t uri_rec[32];
    const uint8_t uri_payload[] = {0x04, 'e', 'x', '.', 'c', 'o'};
    size_t uri_len = append_short_record(
        uri_rec, sizeof(uri_rec), 0, 0xD1, "U", 1, uri_payload, sizeof(uri_payload));

    uint8_t inner_sp[64];
    size_t inner_len = append_short_record(
        inner_sp, sizeof(inner_sp), 0, 0xD1, "Sp", 2, uri_rec, (uint8_t)uri_len);

    uint8_t outer_sp[96];
    size_t outer_len = append_short_record(
        outer_sp, sizeof(outer_sp), 0, 0xD1, "Sp", 2, inner_sp, (uint8_t)inner_len);

    NfcDevice dev;
    init_ul_device(&dev, MfUltralightTypeNTAG213, 0x12, outer_sp, outer_len);

    FuriString* out = furi_string_alloc();
    bool ok = run_ul_parse(&dev, out);
    assert(!ok);
    assert(furi_string_empty(out));
    furi_string_free(out);
}

/* Case 4: Heap-allocated type buffer (> 32 bytes) inside a SmartPoster that hits recursion limit
 * must not leak memory under ASan. */
static void test_heap_type_cleanup_on_recursion_reject(void) {
    const char long_type[] = "application/x-custom-long-record-type-01"; // 40 characters
    const uint8_t dummy_payload[] = {'o', 'k'};
    const uint8_t uri_payload[] = {0x04, 'a'};

    uint8_t uri_rec[16];
    size_t uri_len = append_short_record(
        uri_rec, sizeof(uri_rec), 0, 0xD1, "U", 1, uri_payload, sizeof(uri_payload));

    // Inside outer Sp: R1 has 40-byte heap-allocated type; R2 is a nested Sp that fails
    uint8_t sp_body[128];
    size_t sp_body_len = 0;
    sp_body_len = append_short_record(
        sp_body,
        sizeof(sp_body),
        sp_body_len,
        0x92, // MB | SR | MediaType
        long_type,
        sizeof(long_type) - 1,
        dummy_payload,
        sizeof(dummy_payload));
    sp_body_len = append_short_record(
        sp_body,
        sizeof(sp_body),
        sp_body_len,
        0x51, // ME | SR | Well-Known
        "Sp",
        2,
        uri_rec,
        (uint8_t)uri_len);

    uint8_t msg[160];
    size_t msg_len =
        append_short_record(msg, sizeof(msg), 0, 0xD1, "Sp", 2, sp_body, (uint8_t)sp_body_len);

    NfcDevice dev;
    init_ul_device(&dev, MfUltralightTypeNTAG216, 0x6D, msg, msg_len);

    FuriString* out = furi_string_alloc();
    bool ok = run_ul_parse(&dev, out);
    assert(!ok);
    assert(furi_string_empty(out));
    furi_string_free(out);
}

/* Case 5: Truncated prefixes and empty media types must fall through to "Unknown". */
static void test_truncated_and_empty_type_prefixes(void) {
    const uint8_t payload[] = {'t', 'e', 's', 't'};
    uint8_t msg[128];
    size_t off = 0;

    // R1: Well-Known "S" (prefix of "Sp")
    off = append_short_record(msg, sizeof(msg), off, 0x91, "S", 1, payload, sizeof(payload));
    // R2: MediaType "" (empty, previously matched "application/vnd.bluetooth.ep.oob")
    off = append_short_record(msg, sizeof(msg), off, 0x12, "", 0, payload, sizeof(payload));
    // R3: MediaType "text" (prefix of "text/vcard")
    off = append_short_record(msg, sizeof(msg), off, 0x12, "text", 4, payload, sizeof(payload));
    // R4: MediaType "application/vnd.wfa" (prefix of "application/vnd.wfa.wsc")
    off = append_short_record(
        msg, sizeof(msg), off, 0x52, "application/vnd.wfa", 19, payload, sizeof(payload));

    NfcDevice dev;
    init_ul_device(&dev, MfUltralightTypeNTAG213, 0x12, msg, off);

    FuriString* out = furi_string_alloc();
    bool ok = run_ul_parse(&dev, out);
    const char* s = furi_string_get_cstr(out);
    assert(ok);
    assert(strstr(s, "SmartPoster") == NULL);
    assert(strstr(s, "BT MAC") == NULL);
    assert(strstr(s, "Contact") == NULL);
    assert(strstr(s, "WiFi") == NULL);
    assert(strstr(s, "Well-known Type: S\n") != NULL);
    assert(strstr(s, "Media Type: \n") != NULL);
    assert(strstr(s, "Media Type: text\n") != NULL);
    assert(strstr(s, "Media Type: application/vnd.wfa\n") != NULL);
    furi_string_free(out);
}

/* Case 6: Valid single-level SmartPoster containing URI and Text records still parses. */
static void test_valid_single_level_smartposter(void) {
    uint8_t sp_body[96];
    size_t sp_body_len = 0;

    const uint8_t uri_payload[] = {0x04, 'e', 'x', 'a', 'm', 'p', 'l', 'e', '.', 'c', 'o', 'm'};
    sp_body_len = append_short_record(
        sp_body,
        sizeof(sp_body),
        sp_body_len,
        0x91, // MB | SR | Well-Known
        "U",
        1,
        uri_payload,
        sizeof(uri_payload));

    const uint8_t text_payload[] = {0x02, 'e', 'n', 'H', 'e', 'l', 'l', 'o'};
    sp_body_len = append_short_record(
        sp_body,
        sizeof(sp_body),
        sp_body_len,
        0x51, // ME | SR | Well-Known
        "T",
        1,
        text_payload,
        sizeof(text_payload));

    uint8_t msg[128];
    size_t msg_len =
        append_short_record(msg, sizeof(msg), 0, 0xD1, "Sp", 2, sp_body, (uint8_t)sp_body_len);

    NfcDevice dev;
    init_ul_device(&dev, MfUltralightTypeNTAG213, 0x12, msg, msg_len);

    FuriString* out = furi_string_alloc();
    bool ok = run_ul_parse(&dev, out);
    const char* s = furi_string_get_cstr(out);
    assert(ok);
    assert(strstr(s, "SmartPoster\nContained records below\n") != NULL);
    assert(strstr(s, "SP-R1: URL\nhttps://example.com") != NULL);
    assert(strstr(s, "SP-R2: Text\nHello") != NULL);
    furi_string_free(out);
}

/* Case 7: All exact-length standard Well-Known and Media types still parse. */
static void test_valid_exact_standard_records(void) {
    uint8_t msg[512];
    size_t off = 0;

    const uint8_t uri_payload[] = {0x04, 'f', 'l', 'i', 'p', '.', 'i', 'o'};
    off =
        append_short_record(msg, sizeof(msg), off, 0x91, "U", 1, uri_payload, sizeof(uri_payload));

    const uint8_t text_payload[] = {0x02, 'e', 'n', 'H', 'i'};
    off = append_short_record(
        msg, sizeof(msg), off, 0x11, "T", 1, text_payload, sizeof(text_payload));

    const uint8_t bt_payload[8] = {0x08, 0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
    off = append_short_record(
        msg,
        sizeof(msg),
        off,
        0x12,
        "application/vnd.bluetooth.ep.oob",
        32,
        bt_payload,
        sizeof(bt_payload));

    const char vcard[] = "BEGIN:VCARD\r\nVERSION:3.0\r\nFN:Alice\r\nEND:VCARD";
    off = append_short_record(
        msg, sizeof(msg), off, 0x12, "text/vcard", 10, (const uint8_t*)vcard, sizeof(vcard) - 1);

    // Wi-Fi WSC Credential (0x100E) containing SSID (0x1045) "Net"
    const uint8_t wifi_payload[] = {
        0x10,
        0x0E,
        0x00,
        0x07, // CREDENTIAL_FIELD_ID, len = 7
        0x10,
        0x45,
        0x00,
        0x03, // SSID_FIELD_ID, len = 3
        'N',
        'e',
        't',
    };
    off = append_short_record(
        msg,
        sizeof(msg),
        off,
        0x52, // ME | SR | MediaType
        "application/vnd.wfa.wsc",
        23,
        wifi_payload,
        sizeof(wifi_payload));

    NfcDevice dev;
    init_ul_device(&dev, MfUltralightTypeNTAG216, 0x6D, msg, off);

    FuriString* out = furi_string_alloc();
    bool ok = run_ul_parse(&dev, out);
    const char* s = furi_string_get_cstr(out);
    assert(ok);
    assert(strstr(s, "URL\nhttps://flip.io") != NULL);
    assert(strstr(s, "Text\nHi") != NULL);
    assert(strstr(s, "BT MAC\n") != NULL);
    assert(strstr(s, "Contact\nFN:Alice") != NULL);
    assert(strstr(s, "WiFi\nSSID: Net") != NULL);
    furi_string_free(out);
}

/* Case 8: Non-short WiFi WSC record with payload_len = 0xFFFFFFE3 must not wrap or loop. */
static void test_wifi_record_huge_payload_len_wrap(void) {
    static const char wifi_type[] = "application/vnd.wfa.wsc";
    const size_t type_len = sizeof(wifi_type) - 1;
    uint8_t msg[64];
    size_t off = 0;

    // Record 1 (29B): MB=1, ME=0, SR=0, TNF=2, type_len=23, payload_len=0
    msg[off++] = 0x82;
    msg[off++] = (uint8_t)type_len;
    msg[off++] = 0x00;
    msg[off++] = 0x00;
    msg[off++] = 0x00;
    msg[off++] = 0x00;
    memcpy(msg + off, wifi_type, type_len);
    off += type_len;

    // Record 2 (29B): MB=0, ME=0, SR=0, TNF=2, type_len=23, payload_len=0xFFFFFFE3
    msg[off++] = 0x02;
    msg[off++] = (uint8_t)type_len;
    msg[off++] = 0xFF;
    msg[off++] = 0xFF;
    msg[off++] = 0xFF;
    msg[off++] = 0xE3;
    memcpy(msg + off, wifi_type, type_len);
    off += type_len;

    assert(off == 58);

    NfcDevice dev;
    init_ul_device(&dev, MfUltralightTypeNTAG213, 0x12, msg, off);

    FuriString* out = furi_string_alloc();
    bool ok = run_ul_parse(&dev, out);
    assert(!ok);
    assert(furi_string_empty(out));
    furi_string_free(out);
}

/* Case 9: Short Text ('T') records with payload_len < 3 must return false without underflowing
 * len - 3 or reading canary bytes past the record/TLV terminator. */
static void test_short_text_record_underflow(void) {
    static const char canary[] = "CANARY_OOB_MARKER";
    const uint8_t payloads[2][2] = {
        {'A', 0},
        {0x02, 'e'},
    };

    for(uint8_t plen = 1; plen <= 2; plen++) {
        uint8_t msg[16];
        size_t msg_len =
            append_short_record(msg, sizeof(msg), 0, 0xD1, "T", 1, payloads[plen - 1], plen);

        NfcDevice dev;
        init_ul_device(&dev, MfUltralightTypeNTAG213, 0x12, msg, msg_len);

        // Place canary bytes immediately after TLV header (2B) + msg + terminator (1B)
        uint8_t* user = &dev.ul.page[4].data[0];
        size_t after_tlv = 2 + msg_len + 1;
        memcpy(user + after_tlv, canary, sizeof(canary) - 1);

        FuriString* out = furi_string_alloc();
        bool ok = run_ul_parse(&dev, out);
        assert(!ok);
        assert(furi_string_empty(out));
        assert(strstr(furi_string_get_cstr(out), canary) == NULL);
        furi_string_free(out);
    }
}

/* Case 10: Edge cases that must remain valid: Text record with len == 3 (empty text)
 * and records with payload_len == 0 (Empty). */
static void test_valid_empty_text_and_empty_record(void) {
    uint8_t msg[32];
    size_t off = 0;

    const uint8_t empty_text_payload[] = {0x02, 'e', 'n'};
    off = append_short_record(
        msg, sizeof(msg), off, 0x91, "T", 1, empty_text_payload, sizeof(empty_text_payload));
    off = append_short_record(msg, sizeof(msg), off, 0x51, "T", 1, NULL, 0);

    NfcDevice dev;
    init_ul_device(&dev, MfUltralightTypeNTAG213, 0x12, msg, off);

    FuriString* out = furi_string_alloc();
    bool ok = run_ul_parse(&dev, out);
    const char* s = furi_string_get_cstr(out);
    assert(ok);
    assert(strstr(s, "M1-R1: Text\n") != NULL);
    assert(strstr(s, "M1-R2: Empty\n") != NULL);
    furi_string_free(out);
}

/* Case 11: Out-of-bounds id_len (with heap-allocated type), truncated WiFi TLV fields,
 * and TLV length exceeding card user area must all fail cleanly without leaking memory. */
static void test_oob_id_len_wifi_and_tlv_bounds(void) {
    FuriString* out = furi_string_alloc();

    // Subcase A: id_len exceeds remaining message bytes with heap-allocated type (> 32 bytes)
    {
        const char long_type[] = "application/x-custom-long-record-type-01"; // 40 bytes
        uint8_t msg[64];
        size_t off = 0;
        msg[off++] = 0xDA; // MB | ME | SR | IL | MediaType
        msg[off++] = sizeof(long_type) - 1;
        msg[off++] = 0x00; // payload_len = 0
        msg[off++] = 0x20; // id_len = 32 (exceeds remaining 0 bytes after type)
        memcpy(msg + off, long_type, sizeof(long_type) - 1);
        off += sizeof(long_type) - 1;

        NfcDevice dev;
        init_ul_device(&dev, MfUltralightTypeNTAG213, 0x12, msg, off);
        assert(!run_ul_parse(&dev, out));
        assert(furi_string_empty(out));
    }

    // Subcase B: WiFi record with truncated 2-byte trailing field header (< 4 bytes)
    {
        const uint8_t truncated_wifi[] = {0x10, 0x0E};
        uint8_t msg[64];
        size_t off = append_short_record(
            msg,
            sizeof(msg),
            0,
            0xD2,
            "application/vnd.wfa.wsc",
            23,
            truncated_wifi,
            sizeof(truncated_wifi));

        NfcDevice dev;
        init_ul_device(&dev, MfUltralightTypeNTAG213, 0x12, msg, off);
        assert(!run_ul_parse(&dev, out));
        assert(furi_string_empty(out));
    }

    // Subcase C: WiFi credential field with truncated 2-byte sub-field header (< 4 bytes)
    {
        const uint8_t truncated_cred[] = {0x10, 0x0E, 0x00, 0x02, 0x10, 0x45};
        uint8_t msg[64];
        size_t off = append_short_record(
            msg,
            sizeof(msg),
            0,
            0xD2,
            "application/vnd.wfa.wsc",
            23,
            truncated_cred,
            sizeof(truncated_cred));

        NfcDevice dev;
        init_ul_device(&dev, MfUltralightTypeNTAG213, 0x12, msg, off);
        assert(!run_ul_parse(&dev, out));
        assert(furi_string_empty(out));
    }

    // Subcase D: TLV length exceeding user data area
    {
        NfcDevice dev;
        memset(&dev, 0, sizeof(dev));
        dev.ul.type = MfUltralightTypeNTAG213;
        dev.name = "NTAG213";
        dev.ul.page[3].data[0] = 0xE1;
        dev.ul.page[3].data[1] = 0x10;
        dev.ul.page[3].data[2] = 0x02; // 16 bytes user area
        dev.ul.page[3].data[3] = 0x00;
        // Proprietary TLV with 100-byte length > 16-byte user area
        dev.ul.page[4].data[0] = 0xFD;
        dev.ul.page[4].data[1] = 100;

        assert(!run_ul_parse(&dev, out));
        assert(furi_string_empty(out));
    }

    furi_string_free(out);
}

int main(void) {
    test_empty_type_nested_ntag213();
    test_deep_smartposter_ntag216();
    test_nested_smartposter_depth_2();
    test_heap_type_cleanup_on_recursion_reject();
    test_truncated_and_empty_type_prefixes();
    test_valid_single_level_smartposter();
    test_valid_exact_standard_records();
    test_wifi_record_huge_payload_len_wrap();
    test_short_text_record_underflow();
    test_valid_empty_text_and_empty_record();
    test_oob_id_len_wifi_and_tlv_bounds();
    printf("nfc_ndef_parser: all tests passed\n");
    return 0;
}
