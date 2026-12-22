#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <furi.h>
#include <flipper_format/flipper_format.h>
#include <lib/nfc/protocols/type_4_tag/type_4_tag_i.h>
#include <lib/nfc/protocols/type_4_tag/type_4_tag_listener_i.h>

/* Capture buffer for responses sent via iso14443_4a_listener_send_block */
static uint8_t last_tx[512];
static size_t last_tx_len = 0;

Iso14443_4aError
    iso14443_4a_listener_send_block(Iso14443_4aListener* instance, const BitBuffer* tx_buffer) {
    UNUSED(instance);
    last_tx_len = bit_buffer_get_size_bytes(tx_buffer);
    assert(last_tx_len <= sizeof(last_tx));
    if(last_tx_len > 0) {
        memcpy(last_tx, bit_buffer_get_data(tx_buffer), last_tx_len);
    }
    return Iso14443_4aErrorNone;
}

/* Unused FlipperFormat stubs referenced by type_4_tag_i.c */
bool flipper_format_read_uint32(
    FlipperFormat* flipper_format,
    const char* key,
    uint32_t* data,
    const uint16_t data_size) {
    UNUSED(flipper_format);
    UNUSED(key);
    UNUSED(data);
    UNUSED(data_size);
    return false;
}

bool flipper_format_read_hex(
    FlipperFormat* flipper_format,
    const char* key,
    uint8_t* data,
    const uint16_t data_size) {
    UNUSED(flipper_format);
    UNUSED(key);
    UNUSED(data);
    UNUSED(data_size);
    return false;
}

bool flipper_format_write_uint32(
    FlipperFormat* flipper_format,
    const char* key,
    const uint32_t* data,
    const uint16_t data_size) {
    UNUSED(flipper_format);
    UNUSED(key);
    UNUSED(data);
    UNUSED(data_size);
    return false;
}

bool flipper_format_write_hex(
    FlipperFormat* flipper_format,
    const char* key,
    const uint8_t* data,
    const uint16_t data_size) {
    UNUSED(flipper_format);
    UNUSED(key);
    UNUSED(data);
    UNUSED(data_size);
    return false;
}

typedef struct {
    Type4TagData data;
    Type4TagListener listener;
} TestHarness;

static void harness_init(TestHarness* h, bool is_tag_specific, uint16_t max_len, uint8_t wlock) {
    memset(h, 0, sizeof(*h));
    h->data.is_tag_specific = is_tag_specific;
    h->data.ndef_file_id = TYPE_4_TAG_T4T_NDEF_EF_ID;
    h->data.ndef_max_len = max_len;
    h->data.ndef_read_lock = TYPE_4_TAG_T4T_CC_RW_LOCK_NONE;
    h->data.ndef_write_lock = wlock;
    h->data.ndef_data = simple_array_alloc(&simple_array_config_uint8_t);

    h->listener.data = &h->data;
    h->listener.state = Type4TagListenerStateIdle;
    h->listener.tx_buffer = bit_buffer_alloc(TYPE_4_TAG_BUF_SIZE);
}

static void harness_free(TestHarness* h) {
    bit_buffer_free(h->listener.tx_buffer);
    simple_array_free(h->data.ndef_data);
}

static Type4TagError send_apdu(TestHarness* h, const uint8_t* apdu, size_t len) {
    /* Allocate exact-sized heap buffer so ASan catches even a 1-byte OOB read */
    uint8_t* exact = malloc(len > 0 ? len : 1);
    assert(exact != NULL);
    if(len > 0) {
        memcpy(exact, apdu, len);
    }

    BitBuffer* rx = bit_buffer_alloc(len > 0 ? len : 1);
    bit_buffer_copy_bytes(rx, exact, len);
    free(exact);

    last_tx_len = 0;
    Type4TagError err = type_4_tag_listener_handle_apdu(&h->listener, rx);
    bit_buffer_free(rx);
    return err;
}

static void assert_sw(uint8_t sw1, uint8_t sw2) {
    assert(last_tx_len >= 2);
    assert(last_tx[last_tx_len - 2] == sw1);
    assert(last_tx[last_tx_len - 1] == sw2);
}

static void select_ndef_file(TestHarness* h) {
    static const uint8_t select_app[] = {
        0x00,
        0xA4,
        0x04,
        0x00,
        0x07,
        0xD2,
        0x76,
        0x00,
        0x00,
        0x85,
        0x01,
        0x01,
        0x00,
    };
    static const uint8_t select_file[] = {
        0x00,
        0xA4,
        0x00,
        0x0C,
        0x02,
        0xE1,
        0x04,
    };

    assert(send_apdu(h, select_app, sizeof(select_app)) == Type4TagErrorNone);
    assert_sw(0x90, 0x00);
    assert(h->listener.state == Type4TagListenerStateSelectedApplication);

    assert(send_apdu(h, select_file, sizeof(select_file)) == Type4TagErrorNone);
    assert_sw(0x90, 0x00);
    assert(h->listener.state == Type4TagListenerStateSelectedNdefMessage);
}

static void test_repro_cases_a_b_c_d(void) {
    TestHarness h;
    harness_init(&h, false, 0, TYPE_4_TAG_T4T_CC_RW_LOCK_NONE);
    select_ndef_file(&h);

    /* Case A: offset=0, lc=1 (previously underflowed lc to SIZE_MAX) */
    static const uint8_t case_a[] = {0x00, 0xD6, 0x00, 0x00, 0x01, 0x00};
    assert(send_apdu(&h, case_a, sizeof(case_a)) == Type4TagErrorNone);
    assert_sw(0x90, 0x00);
    assert(simple_array_get_count(h.data.ndef_data) == 0);

    /* Case B: offset=1, lc=2 (previously advanced data += 1 twice / OOB read) */
    static const uint8_t case_b[] = {0x00, 0xD6, 0x00, 0x01, 0x02, 0x04, 0x41};
    assert(send_apdu(&h, case_b, sizeof(case_b)) == Type4TagErrorNone);
    assert_sw(0x90, 0x00);
    assert(simple_array_get_count(h.data.ndef_data) == 4);
    const uint8_t* ndef = simple_array_cget_data(h.data.ndef_data);
    assert(ndef[0] == 0x41);

    /* Case C: offset=0, lc=2, NLEN=0xFFFF (exceeds TYPE_4_TAG_DEFAULT_NDEF_SIZE=2046) */
    static const uint8_t case_c[] = {0x00, 0xD6, 0x00, 0x00, 0x02, 0xFF, 0xFF};
    assert(send_apdu(&h, case_c, sizeof(case_c)) == Type4TagErrorNone);
    assert_sw(0x6B, 0x00);
    assert(simple_array_get_count(h.data.ndef_data) == 4);
    assert(simple_array_get_count(h.data.ndef_data) <= TYPE_4_TAG_DEFAULT_NDEF_SIZE);
    ndef = simple_array_cget_data(h.data.ndef_data);
    assert(ndef[0] == 0x41);

    /* Case D: offset=0, lc=0 (previously NULL dereference in bit_lib_bytes_to_num_be) */
    static const uint8_t case_d[] = {0x00, 0xD6, 0x00, 0x00};
    assert(send_apdu(&h, case_d, sizeof(case_d)) == Type4TagErrorNone);
    assert_sw(0x90, 0x00);
    assert(simple_array_get_count(h.data.ndef_data) == 4);

    harness_free(&h);
}

static void test_partial_nlen_preservation(void) {
    TestHarness h;
    harness_init(&h, false, 0, TYPE_4_TAG_T4T_CC_RW_LOCK_NONE);
    select_ndef_file(&h);

    /* Set NLEN to 0x0105 (261 bytes) */
    static const uint8_t set_261[] = {0x00, 0xD6, 0x00, 0x00, 0x02, 0x01, 0x05};
    assert(send_apdu(&h, set_261, sizeof(set_261)) == Type4TagErrorNone);
    assert_sw(0x90, 0x00);
    assert(simple_array_get_count(h.data.ndef_data) == 0x0105);

    /* Write only high byte of NLEN to 0x00 -> low byte 0x05 must be preserved */
    static const uint8_t set_hi_00[] = {0x00, 0xD6, 0x00, 0x00, 0x01, 0x00};
    assert(send_apdu(&h, set_hi_00, sizeof(set_hi_00)) == Type4TagErrorNone);
    assert_sw(0x90, 0x00);
    assert(simple_array_get_count(h.data.ndef_data) == 0x0005);

    /* Write only low byte of NLEN to 0x0A -> high byte 0x00 preserved, len becomes 10 */
    static const uint8_t set_lo_0a[] = {0x00, 0xD6, 0x00, 0x01, 0x01, 0x0A};
    assert(send_apdu(&h, set_lo_0a, sizeof(set_lo_0a)) == Type4TagErrorNone);
    assert_sw(0x90, 0x00);
    assert(simple_array_get_count(h.data.ndef_data) == 0x000A);

    /* Writing high byte 0xFF would make NLEN=0xFF0A > 2046 -> must reject with 6B 00 */
    static const uint8_t set_hi_ff[] = {0x00, 0xD6, 0x00, 0x00, 0x01, 0xFF};
    assert(send_apdu(&h, set_hi_ff, sizeof(set_hi_ff)) == Type4TagErrorNone);
    assert_sw(0x6B, 0x00);
    assert(simple_array_get_count(h.data.ndef_data) == 0x000A);

    /* Resetting NLEN to 0x0000 empties ndef_data without calling simple_array_init(..., 0) */
    static const uint8_t reset_zero[] = {0x00, 0xD6, 0x00, 0x00, 0x02, 0x00, 0x00};
    assert(send_apdu(&h, reset_zero, sizeof(reset_zero)) == Type4TagErrorNone);
    assert_sw(0x90, 0x00);
    assert(simple_array_get_count(h.data.ndef_data) == 0);

    harness_free(&h);
}

static void test_normal_multi_chunk_ndef_write(void) {
    TestHarness h;
    harness_init(&h, false, 0, TYPE_4_TAG_T4T_CC_RW_LOCK_NONE);
    select_ndef_file(&h);

    /* Step 1: Write NLEN = 0x0000 */
    static const uint8_t clear_nlen[] = {0x00, 0xD6, 0x00, 0x00, 0x02, 0x00, 0x00};
    assert(send_apdu(&h, clear_nlen, sizeof(clear_nlen)) == Type4TagErrorNone);
    assert_sw(0x90, 0x00);
    assert(simple_array_get_count(h.data.ndef_data) == 0);

    /* Step 2: Write first chunk of NDEF payload at offset 2 */
    static const uint8_t chunk1[] = {
        0x00,
        0xD6,
        0x00,
        0x02,
        0x05,
        0xD1,
        0x01,
        0x06,
        0x54,
        0x02,
    };
    assert(send_apdu(&h, chunk1, sizeof(chunk1)) == Type4TagErrorNone);
    assert_sw(0x90, 0x00);
    assert(simple_array_get_count(h.data.ndef_data) == 5);

    /* Step 3: Write second chunk at offset 7 (2 + 5) */
    static const uint8_t chunk2[] = {
        0x00,
        0xD6,
        0x00,
        0x07,
        0x05,
        'e',
        'n',
        'H',
        'i',
        '!',
    };
    assert(send_apdu(&h, chunk2, sizeof(chunk2)) == Type4TagErrorNone);
    assert_sw(0x90, 0x00);
    assert(simple_array_get_count(h.data.ndef_data) == 10);

    /* Step 4: Write final 2-byte NLEN = 0x000A at offset 0 */
    static const uint8_t final_nlen[] = {0x00, 0xD6, 0x00, 0x00, 0x02, 0x00, 0x0A};
    assert(send_apdu(&h, final_nlen, sizeof(final_nlen)) == Type4TagErrorNone);
    assert_sw(0x90, 0x00);
    assert(simple_array_get_count(h.data.ndef_data) == 10);

    static const uint8_t expected_payload[] = {
        0xD1,
        0x01,
        0x06,
        0x54,
        0x02,
        'e',
        'n',
        'H',
        'i',
        '!',
    };
    assert(
        memcmp(
            simple_array_cget_data(h.data.ndef_data),
            expected_payload,
            sizeof(expected_payload)) == 0);

    /* Read back via READ BINARY from offset 0 (2-byte NLEN + 10-byte payload) */
    static const uint8_t read_all[] = {0x00, 0xB0, 0x00, 0x00, 0x0C};
    assert(send_apdu(&h, read_all, sizeof(read_all)) == Type4TagErrorNone);
    assert_sw(0x90, 0x00);
    assert(last_tx_len == 14);
    assert(last_tx[0] == 0x00 && last_tx[1] == 0x0A);
    assert(memcmp(&last_tx[2], expected_payload, sizeof(expected_payload)) == 0);

    harness_free(&h);
}

static void test_tag_specific_max_len_and_write_lock(void) {
    /* Tag-specific max length = 16 bytes, unlocked */
    TestHarness h;
    harness_init(&h, true, 16, TYPE_4_TAG_T4T_CC_RW_LOCK_NONE);
    select_ndef_file(&h);

    /* NLEN = 16 succeeds */
    static const uint8_t nlen_16[] = {0x00, 0xD6, 0x00, 0x00, 0x02, 0x00, 0x10};
    assert(send_apdu(&h, nlen_16, sizeof(nlen_16)) == Type4TagErrorNone);
    assert_sw(0x90, 0x00);
    assert(simple_array_get_count(h.data.ndef_data) == 16);

    /* NLEN = 17 rejected with 6B 00 */
    static const uint8_t nlen_17[] = {0x00, 0xD6, 0x00, 0x00, 0x02, 0x00, 0x11};
    assert(send_apdu(&h, nlen_17, sizeof(nlen_17)) == Type4TagErrorNone);
    assert_sw(0x6B, 0x00);
    assert(simple_array_get_count(h.data.ndef_data) == 16);

    /* Offset past 2 + 16 rejected with 6B 00 even when lc == 0 */
    static const uint8_t offset_oob[] = {0x00, 0xD6, 0x00, 0x13};
    assert(send_apdu(&h, offset_oob, sizeof(offset_oob)) == Type4TagErrorNone);
    assert_sw(0x6B, 0x00);

    harness_free(&h);

    /* Tag-specific write-locked (0xFF) rejects UPDATE BINARY with 6A 81 */
    harness_init(&h, true, 64, 0xFF);
    select_ndef_file(&h);

    static const uint8_t write_locked[] = {0x00, 0xD6, 0x00, 0x00, 0x02, 0x00, 0x04};
    assert(send_apdu(&h, write_locked, sizeof(write_locked)) == Type4TagErrorNone);
    assert_sw(0x6A, 0x81);
    assert(simple_array_get_count(h.data.ndef_data) == 0);

    harness_free(&h);
}

int main(void) {
    test_repro_cases_a_b_c_d();
    test_partial_nlen_preservation();
    test_normal_multi_chunk_ndef_write();
    test_tag_specific_max_len_and_write_lock();
    printf("nfc_type_4_tag_write: all tests passed\n");
    return 0;
}
