#include <assert.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include <furi.h>
#include <lib/nfc/helpers/iso14443_4_layer.h>
#include <lib/nfc/helpers/nxp_native_command.h>
#include <lib/nfc/protocols/iso14443_4a/iso14443_4a_poller_i.h>

#define MAX_MOCK_FRAMES (160U)
#define MAX_FRAME_LEN   (64U)

typedef struct {
    uint8_t payload[MAX_FRAME_LEN];
    size_t len; /* Payload bytes after PCB (0 means 1-byte PCB-only I-block) */
} MockFrame;

typedef struct {
    MockFrame frames[MAX_MOCK_FRAMES];
    size_t frame_count;
    size_t tx_calls;
    bool repeat_last;
} MockCard;

static MockCard g_card;

static void mock_card_reset(void) {
    memset(&g_card, 0, sizeof(g_card));
}

static void mock_card_push(const uint8_t* payload, size_t len) {
    assert(g_card.frame_count < MAX_MOCK_FRAMES);
    assert(len <= MAX_FRAME_LEN);
    MockFrame* f = &g_card.frames[g_card.frame_count++];
    f->len = len;
    if(len > 0) {
        memcpy(f->payload, payload, len);
    }
}

/* Stubs for unused iso14443_4a_poller_i.c dependencies */
Iso14443_3aError iso14443_3a_poller_halt(Iso14443_3aPoller* instance) {
    UNUSED(instance);
    return Iso14443_3aErrorNone;
}

Iso14443_4aError iso14443_4a_process_error(Iso14443_3aError error) {
    return error == Iso14443_3aErrorNone ? Iso14443_4aErrorNone : Iso14443_4aErrorProtocol;
}

bool iso14443_4a_ats_parse(Iso14443_4aAtsData* data, const BitBuffer* buf) {
    UNUSED(data);
    UNUSED(buf);
    return false;
}

uint32_t iso14443_4a_get_fwt_fc_max(const Iso14443_4aData* data) {
    UNUSED(data);
    return 40000;
}

/* Mock RF exchange: echoes tx PCB followed by the scripted card payload */
Iso14443_3aError iso14443_3a_poller_send_standard_frame(
    Iso14443_3aPoller* instance,
    const BitBuffer* tx_buffer,
    BitBuffer* rx_buffer,
    uint32_t fwt) {
    UNUSED(instance);
    UNUSED(fwt);

    /* Safety bound so a regression in AF chaining fails fast instead of hanging */
    assert(g_card.tx_calls < 512U);
    assert(bit_buffer_get_size_bytes(tx_buffer) >= 1U);

    const uint8_t pcb = bit_buffer_get_byte(tx_buffer, 0);
    size_t idx = g_card.tx_calls++;
    if(idx >= g_card.frame_count) {
        if(g_card.repeat_last && g_card.frame_count > 0) {
            idx = g_card.frame_count - 1;
        } else {
            return Iso14443_3aErrorTimeout;
        }
    }

    const MockFrame* f = &g_card.frames[idx];
    bit_buffer_reset(rx_buffer);
    bit_buffer_append_byte(rx_buffer, pcb);
    if(f->len > 0) {
        bit_buffer_append_bytes(rx_buffer, f->payload, f->len);
    }
    return Iso14443_3aErrorNone;
}

typedef struct {
    Iso14443_4aPoller poller;
    BitBuffer* input;
    BitBuffer* result;
    BitBuffer* tx;
    BitBuffer* rx;
} TestHarness;

static void harness_init(TestHarness* h, size_t result_capacity) {
    memset(h, 0, sizeof(*h));
    h->poller.iso14443_4_layer = iso14443_4_layer_alloc();
    h->poller.tx_buffer = bit_buffer_alloc(256);
    h->poller.rx_buffer = bit_buffer_alloc(256);
    h->input = bit_buffer_alloc(64);
    h->result = bit_buffer_alloc(result_capacity);
    h->tx = bit_buffer_alloc(256);
    h->rx = bit_buffer_alloc(256);

    bit_buffer_append_byte(h->input, 0x60); /* GET_VERSION */
}

static void harness_free(TestHarness* h) {
    bit_buffer_free(h->rx);
    bit_buffer_free(h->tx);
    bit_buffer_free(h->result);
    bit_buffer_free(h->input);
    bit_buffer_free(h->poller.rx_buffer);
    bit_buffer_free(h->poller.tx_buffer);
    iso14443_4_layer_free(h->poller.iso14443_4_layer);
}

/* Scenario 1: ISO-wrapped 1-byte continuation (rx_size=1 < 2) must not underflow */
static void test_iso_wrapped_short_continuation(void) {
    TestHarness h;
    harness_init(&h, 256);
    mock_card_reset();

    const uint8_t init_payload[] = {0x04, 0x91, 0xAF};
    const uint8_t short_cont[] = {0x00};
    mock_card_push(init_payload, sizeof(init_payload));
    mock_card_push(short_cont, sizeof(short_cont));

    NxpNativeCommandStatus status = NXP_NATIVE_COMMAND_STATUS_OPERATION_OK;
    Iso14443_4aError err = nxp_native_command_iso14443_4a_poller(
        &h.poller, &status, h.input, h.result, NxpNativeCommandModeIsoWrapped, h.tx, h.rx);

    assert(err == Iso14443_4aErrorNone);
    assert(status == NXP_NATIVE_COMMAND_STATUS_LENGTH_ERROR);
    assert(g_card.tx_calls == 2U);
    assert(bit_buffer_get_size_bytes(h.result) == 1U);
    assert(bit_buffer_get_byte(h.result, 0) == 0x04);

    harness_free(&h);
}

/* ISO-wrapped 0-byte continuation and bad SW1 continuation must break immediately */
static void test_iso_wrapped_empty_and_bad_sw1_continuation(void) {
    TestHarness h;
    harness_init(&h, 256);

    /* 0-byte continuation [pcb] */
    mock_card_reset();
    const uint8_t init_payload[] = {0x04, 0x91, 0xAF};
    mock_card_push(init_payload, sizeof(init_payload));
    mock_card_push(NULL, 0);

    NxpNativeCommandStatus status = NXP_NATIVE_COMMAND_STATUS_OPERATION_OK;
    Iso14443_4aError err = nxp_native_command_iso14443_4a_poller(
        &h.poller, &status, h.input, h.result, NxpNativeCommandModeIsoWrapped, h.tx, h.rx);

    assert(err == Iso14443_4aErrorNone);
    assert(status == NXP_NATIVE_COMMAND_STATUS_LENGTH_ERROR);
    assert(g_card.tx_calls == 2U);
    assert(bit_buffer_get_size_bytes(h.result) == 1U);

    /* Bad SW1 continuation [pcb, 0xAA, 0x6A, 0x82] */
    mock_card_reset();
    const uint8_t bad_sw1_cont[] = {0xAA, 0x6A, 0x82};
    mock_card_push(init_payload, sizeof(init_payload));
    mock_card_push(bad_sw1_cont, sizeof(bad_sw1_cont));

    status = NXP_NATIVE_COMMAND_STATUS_OPERATION_OK;
    err = nxp_native_command_iso14443_4a_poller(
        &h.poller, &status, h.input, h.result, NxpNativeCommandModeIsoWrapped, h.tx, h.rx);

    assert(err == Iso14443_4aErrorNone);
    assert(status == NXP_NATIVE_COMMAND_STATUS_LENGTH_ERROR);
    assert(g_card.tx_calls == 2U);
    assert(bit_buffer_get_size_bytes(h.result) == 1U);
    assert(bit_buffer_get_byte(h.result, 0) == 0x04);

    harness_free(&h);
}

/* Scenario 2: Plain 0-byte continuation (rx_size=0 < 1) must not call memcpy(SIZE_MAX) */
static void test_plain_empty_continuation(void) {
    TestHarness h;
    harness_init(&h, 256);
    mock_card_reset();

    const uint8_t init_payload[] = {0xAF, 0x04, 0x01};
    mock_card_push(init_payload, sizeof(init_payload));
    mock_card_push(NULL, 0);

    NxpNativeCommandStatus status = NXP_NATIVE_COMMAND_STATUS_OPERATION_OK;
    Iso14443_4aError err = nxp_native_command_iso14443_4a_poller(
        &h.poller, &status, h.input, h.result, NxpNativeCommandModePlain, h.tx, h.rx);

    assert(err == Iso14443_4aErrorNone);
    assert(status == NXP_NATIVE_COMMAND_STATUS_LENGTH_ERROR);
    assert(g_card.tx_calls == 2U);
    assert(bit_buffer_get_size_bytes(h.result) == 2U);
    assert(bit_buffer_get_byte(h.result, 0) == 0x04);
    assert(bit_buffer_get_byte(h.result, 1) == 0x01);

    harness_free(&h);
}

/* Scenario 3a: Repeated 0xAF in ISO-wrapped mode terminates within frame limit */
static void test_repeated_af_bounded_iso_wrapped(void) {
    TestHarness h;
    harness_init(&h, 256);
    mock_card_reset();

    const uint8_t af_loop[] = {0x91, 0xAF};
    mock_card_push(af_loop, sizeof(af_loop));
    g_card.repeat_last = true;

    NxpNativeCommandStatus status = NXP_NATIVE_COMMAND_STATUS_OPERATION_OK;
    Iso14443_4aError err = nxp_native_command_iso14443_4a_poller(
        &h.poller, &status, h.input, h.result, NxpNativeCommandModeIsoWrapped, h.tx, h.rx);

    assert(err == Iso14443_4aErrorNone);
    assert(status == NXP_NATIVE_COMMAND_STATUS_LENGTH_ERROR);
    assert(g_card.tx_calls == 129U); /* 1 initial + 128 additional frames */

    harness_free(&h);
}

/* Scenario 3b: Repeated 0xAF in plain mode terminates within frame limit */
static void test_repeated_af_bounded_plain(void) {
    TestHarness h;
    harness_init(&h, 256);
    mock_card_reset();

    const uint8_t af_loop[] = {0xAF};
    mock_card_push(af_loop, sizeof(af_loop));
    g_card.repeat_last = true;

    NxpNativeCommandStatus status = NXP_NATIVE_COMMAND_STATUS_OPERATION_OK;
    Iso14443_4aError err = nxp_native_command_iso14443_4a_poller(
        &h.poller, &status, h.input, h.result, NxpNativeCommandModePlain, h.tx, h.rx);

    assert(err == Iso14443_4aErrorNone);
    assert(status == NXP_NATIVE_COMMAND_STATUS_LENGTH_ERROR);
    assert(g_card.tx_calls == 129U); /* 1 initial + 128 additional frames */

    harness_free(&h);
}

/* Valid multi-frame reads in ISO-wrapped mode, including empty final continuation */
static void test_valid_multiframe_iso_wrapped(void) {
    TestHarness h;
    harness_init(&h, 256);
    mock_card_reset();

    const uint8_t f0[] = {0x01, 0x02, 0x91, 0xAF};
    const uint8_t f1[] = {0x03, 0x04, 0x91, 0xAF};
    const uint8_t f2[] = {0x05, 0x91, 0x00};
    mock_card_push(f0, sizeof(f0));
    mock_card_push(f1, sizeof(f1));
    mock_card_push(f2, sizeof(f2));

    NxpNativeCommandStatus status = NXP_NATIVE_COMMAND_STATUS_LENGTH_ERROR;
    Iso14443_4aError err = nxp_native_command_iso14443_4a_poller(
        &h.poller, &status, h.input, h.result, NxpNativeCommandModeIsoWrapped, h.tx, h.rx);

    assert(err == Iso14443_4aErrorNone);
    assert(status == NXP_NATIVE_COMMAND_STATUS_OPERATION_OK);
    const uint8_t expected[] = {0x01, 0x02, 0x03, 0x04, 0x05};
    assert(bit_buffer_get_size_bytes(h.result) == sizeof(expected));
    assert(memcmp(bit_buffer_get_data(h.result), expected, sizeof(expected)) == 0);

    /* Empty final continuation [pcb, 0x91, 0x00] */
    mock_card_reset();
    const uint8_t f_end[] = {0x91, 0x00};
    mock_card_push(f0, sizeof(f0));
    mock_card_push(f_end, sizeof(f_end));

    status = NXP_NATIVE_COMMAND_STATUS_LENGTH_ERROR;
    err = nxp_native_command_iso14443_4a_poller(
        &h.poller, &status, h.input, h.result, NxpNativeCommandModeIsoWrapped, h.tx, h.rx);

    assert(err == Iso14443_4aErrorNone);
    assert(status == NXP_NATIVE_COMMAND_STATUS_OPERATION_OK);
    assert(bit_buffer_get_size_bytes(h.result) == 2U);
    assert(bit_buffer_get_byte(h.result, 0) == 0x01);
    assert(bit_buffer_get_byte(h.result, 1) == 0x02);

    harness_free(&h);
}

/* Valid multi-frame reads in plain mode, including empty final continuation */
static void test_valid_multiframe_plain(void) {
    TestHarness h;
    harness_init(&h, 256);
    mock_card_reset();

    const uint8_t f0[] = {0xAF, 0x10, 0x20};
    const uint8_t f1[] = {0xAF, 0x30};
    const uint8_t f2[] = {0x00, 0x40, 0x50};
    mock_card_push(f0, sizeof(f0));
    mock_card_push(f1, sizeof(f1));
    mock_card_push(f2, sizeof(f2));

    NxpNativeCommandStatus status = NXP_NATIVE_COMMAND_STATUS_LENGTH_ERROR;
    Iso14443_4aError err = nxp_native_command_iso14443_4a_poller(
        &h.poller, &status, h.input, h.result, NxpNativeCommandModePlain, h.tx, h.rx);

    assert(err == Iso14443_4aErrorNone);
    assert(status == NXP_NATIVE_COMMAND_STATUS_OPERATION_OK);
    const uint8_t expected[] = {0x10, 0x20, 0x30, 0x40, 0x50};
    assert(bit_buffer_get_size_bytes(h.result) == sizeof(expected));
    assert(memcmp(bit_buffer_get_data(h.result), expected, sizeof(expected)) == 0);

    /* Empty final continuation [pcb, 0x00] */
    mock_card_reset();
    const uint8_t f_end[] = {0x00};
    mock_card_push(f0, sizeof(f0));
    mock_card_push(f_end, sizeof(f_end));

    status = NXP_NATIVE_COMMAND_STATUS_LENGTH_ERROR;
    err = nxp_native_command_iso14443_4a_poller(
        &h.poller, &status, h.input, h.result, NxpNativeCommandModePlain, h.tx, h.rx);

    assert(err == Iso14443_4aErrorNone);
    assert(status == NXP_NATIVE_COMMAND_STATUS_OPERATION_OK);
    assert(bit_buffer_get_size_bytes(h.result) == 2U);
    assert(bit_buffer_get_byte(h.result, 0) == 0x10);
    assert(bit_buffer_get_byte(h.result, 1) == 0x20);

    harness_free(&h);
}

/* Boundary test: exactly 128 additional frames (129 total) succeeds */
static void test_valid_max_128_additional_frames(void) {
    TestHarness h;
    harness_init(&h, 256);
    mock_card_reset();

    const uint8_t cont[] = {0xBB, 0x91, 0xAF};
    const uint8_t done[] = {0xCC, 0x91, 0x00};
    for(size_t i = 0; i < 128U; i++) {
        mock_card_push(cont, sizeof(cont));
    }
    mock_card_push(done, sizeof(done));

    NxpNativeCommandStatus status = NXP_NATIVE_COMMAND_STATUS_LENGTH_ERROR;
    Iso14443_4aError err = nxp_native_command_iso14443_4a_poller(
        &h.poller, &status, h.input, h.result, NxpNativeCommandModeIsoWrapped, h.tx, h.rx);

    assert(err == Iso14443_4aErrorNone);
    assert(status == NXP_NATIVE_COMMAND_STATUS_OPERATION_OK);
    assert(g_card.tx_calls == 129U);
    assert(bit_buffer_get_size_bytes(h.result) == 129U);
    assert(bit_buffer_get_byte(h.result, 0) == 0xBB);
    assert(bit_buffer_get_byte(h.result, 128) == 0xCC);

    harness_free(&h);
}

/* Result buffer capacity overflow in continuation frame is safely ignored */
static void test_result_buffer_capacity_overflow_ignored(void) {
    TestHarness h;
    harness_init(&h, 4);
    mock_card_reset();

    const uint8_t f0[] = {0x01, 0x02, 0x03, 0x91, 0xAF};
    const uint8_t f1[] = {0x04, 0x05, 0x06, 0x07, 0x91, 0x00};
    mock_card_push(f0, sizeof(f0));
    mock_card_push(f1, sizeof(f1));

    NxpNativeCommandStatus status = NXP_NATIVE_COMMAND_STATUS_LENGTH_ERROR;
    Iso14443_4aError err = nxp_native_command_iso14443_4a_poller(
        &h.poller, &status, h.input, h.result, NxpNativeCommandModeIsoWrapped, h.tx, h.rx);

    assert(err == Iso14443_4aErrorNone);
    assert(status == NXP_NATIVE_COMMAND_STATUS_OPERATION_OK);
    assert(bit_buffer_get_size_bytes(h.result) == 3U);

    harness_free(&h);
}

/* Direct bit_buffer_append_right tests, including furi_check on start_index > other_size */
static void test_bit_buffer_append_right_guards(void) {
    BitBuffer* dst = bit_buffer_alloc(8);
    BitBuffer* src = bit_buffer_alloc(8);

    bit_buffer_append_byte(dst, 0xAA);

    /* Zero-length append from empty source at start_index=0 is a safe no-op */
    bit_buffer_append_right(dst, src, 0);
    assert(bit_buffer_get_size_bytes(dst) == 1U);

    /* Zero-length append from partial-byte source at start_index=1 must not underflow size_bits */
    bit_buffer_append_bit(src, true);
    bit_buffer_append_bit(src, false);
    bit_buffer_append_right(dst, src, 1);
    assert(bit_buffer_get_size(dst) == 8U);

    /* Valid append from non-empty source */
    bit_buffer_reset(src);
    bit_buffer_append_byte(src, 0x11);
    bit_buffer_append_byte(src, 0x22);
    bit_buffer_append_byte(src, 0x33);
    bit_buffer_append_right(dst, src, 1);
    assert(bit_buffer_get_size_bytes(dst) == 3U);
    assert(bit_buffer_get_byte(dst, 0) == 0xAA);
    assert(bit_buffer_get_byte(dst, 1) == 0x22);
    assert(bit_buffer_get_byte(dst, 2) == 0x33);

    /* Out-of-bounds start_index > other_size must trigger furi_check (SIGABRT), not memcpy(SIZE_MAX) */
    bit_buffer_reset(src);
    fflush(stdout);
    fflush(stderr);
    pid_t pid = fork();
    assert(pid >= 0);
    if(pid == 0) {
        /* Silence expected furi_check stderr message in child */
        if(!freopen("/dev/null", "w", stderr)) {
            _exit(2);
        }
        bit_buffer_append_right(dst, src, 1);
        _exit(0);
    }
    int wstatus = 0;
    assert(waitpid(pid, &wstatus, 0) == pid);
    assert(WIFSIGNALED(wstatus) && WTERMSIG(wstatus) == SIGABRT);

    bit_buffer_free(src);
    bit_buffer_free(dst);
}

int main(void) {
    test_iso_wrapped_short_continuation();
    test_iso_wrapped_empty_and_bad_sw1_continuation();
    test_plain_empty_continuation();
    test_repeated_af_bounded_iso_wrapped();
    test_repeated_af_bounded_plain();
    test_valid_multiframe_iso_wrapped();
    test_valid_multiframe_plain();
    test_valid_max_128_additional_frames();
    test_result_buffer_capacity_overflow_ignored();
    test_bit_buffer_append_right_guards();
    printf("nfc_nxp_native_command: all tests passed\n");
    return 0;
}
