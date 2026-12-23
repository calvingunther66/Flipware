/* Host regression test for NFC poller RX BitBuffer capacity guards in lib/nfc/nfc.c.
 *
 * Verifies that nfc_poller_trx, nfc_iso14443a_poller_trx_short_frame, and
 * nfc_iso14443a_poller_trx_sdd_frame:
 *   1. Copy exact bits and return NfcErrorNone when rx_bits fits in rx_buffer.
 *   2. Return NfcErrorInternal without aborting (SIGABRT) or mutating rx_buffer
 *      when rx_bits exceeds bit_buffer_get_capacity_bytes(rx_buffer) * 8.
 */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <furi/furi.h>
#include <furi_hal_nfc.h>
#include <nfc/nfc.h>
#include <toolbox/bit_buffer.h>

#define BITS_IN_BYTE (8U)

/* ---------------- Minimal FuriThread synchronous stub ---------------- */

struct FuriThread {
    FuriThreadCallback callback;
    void* context;
};

FuriThread* furi_thread_alloc(void) {
    return calloc(1, sizeof(FuriThread));
}

void furi_thread_free(FuriThread* thread) {
    free(thread);
}

void furi_thread_set_name(FuriThread* thread, const char* name) {
    (void)thread;
    (void)name;
}

void furi_thread_set_context(FuriThread* thread, void* context) {
    thread->context = context;
}

void furi_thread_set_priority(FuriThread* thread, FuriThreadPriority priority) {
    (void)thread;
    (void)priority;
}

void furi_thread_set_stack_size(FuriThread* thread, size_t stack_size) {
    (void)thread;
    (void)stack_size;
}

void furi_thread_set_callback(FuriThread* thread, FuriThreadCallback callback) {
    thread->callback = callback;
}

void furi_thread_start(FuriThread* thread) {
    assert(thread && thread->callback);
    thread->callback(thread->context);
}

bool furi_thread_join(FuriThread* thread) {
    (void)thread;
    return true;
}

void furi_delay_ms(uint32_t milliseconds) {
    (void)milliseconds;
}

/* ---------------- Mock NFC HAL state & stubs ---------------- */

static uint8_t mock_rx_payload[256];
static size_t mock_rx_bits = 0;
static int mock_event_step = 0;

static void mock_set_rx_frame(size_t bits) {
    assert(bits <= sizeof(mock_rx_payload) * BITS_IN_BYTE);
    for(size_t i = 0; i < sizeof(mock_rx_payload); i++) {
        mock_rx_payload[i] = (uint8_t)(0xA0U ^ (i * 13U));
    }
    mock_rx_bits = bits;
}

FuriHalNfcError furi_hal_nfc_acquire(void) {
    return FuriHalNfcErrorNone;
}

FuriHalNfcError furi_hal_nfc_release(void) {
    return FuriHalNfcErrorNone;
}

FuriHalNfcError furi_hal_nfc_low_power_mode_start(void) {
    return FuriHalNfcErrorNone;
}

FuriHalNfcError furi_hal_nfc_low_power_mode_stop(void) {
    return FuriHalNfcErrorNone;
}

FuriHalNfcError furi_hal_nfc_set_mode(FuriHalNfcMode mode, FuriHalNfcTech tech) {
    (void)mode;
    (void)tech;
    return FuriHalNfcErrorNone;
}

FuriHalNfcError furi_hal_nfc_reset_mode(void) {
    return FuriHalNfcErrorNone;
}

FuriHalNfcError furi_hal_nfc_poller_field_on(void) {
    return FuriHalNfcErrorNone;
}

FuriHalNfcError furi_hal_nfc_event_start(void) {
    return FuriHalNfcErrorNone;
}

FuriHalNfcError furi_hal_nfc_abort(void) {
    return FuriHalNfcErrorNone;
}

FuriHalNfcError furi_hal_nfc_trx_reset(void) {
    mock_event_step = 0;
    return FuriHalNfcErrorNone;
}

bool furi_hal_nfc_timer_block_tx_is_running(void) {
    return false;
}

void furi_hal_nfc_timer_fwt_start(uint32_t time_fc) {
    (void)time_fc;
}

void furi_hal_nfc_timer_fwt_stop(void) {
}

void furi_hal_nfc_timer_block_tx_start(uint32_t time_fc) {
    (void)time_fc;
}

void furi_hal_nfc_timer_block_tx_start_us(uint32_t time_us) {
    (void)time_us;
}

void furi_hal_nfc_timer_block_tx_stop(void) {
}

FuriHalNfcEvent furi_hal_nfc_poller_wait_event(uint32_t timeout_ms) {
    (void)timeout_ms;
    switch(mock_event_step++) {
    case 0:
        return FuriHalNfcEventTxEnd;
    case 1:
        return FuriHalNfcEventRxStart;
    default:
        return FuriHalNfcEventRxEnd;
    }
}

FuriHalNfcEvent furi_hal_nfc_listener_wait_event(uint32_t timeout_ms) {
    (void)timeout_ms;
    return FuriHalNfcEventAbortRequest;
}

FuriHalNfcError furi_hal_nfc_poller_tx(const uint8_t* tx_data, size_t tx_bits) {
    (void)tx_data;
    (void)tx_bits;
    return FuriHalNfcErrorNone;
}

FuriHalNfcError furi_hal_nfc_poller_rx(uint8_t* rx_data, size_t rx_data_size, size_t* rx_bits) {
    size_t copy_bytes = (mock_rx_bits + BITS_IN_BYTE - 1U) / BITS_IN_BYTE;
    assert(copy_bytes <= rx_data_size);
    memcpy(rx_data, mock_rx_payload, copy_bytes);
    *rx_bits = mock_rx_bits;
    return FuriHalNfcErrorNone;
}

FuriHalNfcError furi_hal_nfc_listener_tx(const uint8_t* tx_data, size_t tx_bits) {
    (void)tx_data;
    (void)tx_bits;
    return FuriHalNfcErrorNone;
}

FuriHalNfcError furi_hal_nfc_listener_rx(uint8_t* rx_data, size_t rx_data_size, size_t* rx_bits) {
    (void)rx_data;
    (void)rx_data_size;
    *rx_bits = 0;
    return FuriHalNfcErrorNone;
}

FuriHalNfcError furi_hal_nfc_listener_idle(void) {
    return FuriHalNfcErrorNone;
}

FuriHalNfcError furi_hal_nfc_listener_sleep(void) {
    return FuriHalNfcErrorNone;
}

FuriHalNfcError furi_hal_nfc_listener_enable_rx(void) {
    return FuriHalNfcErrorNone;
}

FuriHalNfcError furi_hal_nfc_iso14443a_poller_trx_short_frame(FuriHalNfcaShortFrame frame) {
    (void)frame;
    return FuriHalNfcErrorNone;
}

FuriHalNfcError furi_hal_nfc_iso14443a_tx_sdd_frame(const uint8_t* tx_data, size_t tx_bits) {
    (void)tx_data;
    (void)tx_bits;
    return FuriHalNfcErrorNone;
}

FuriHalNfcError
    furi_hal_nfc_iso14443a_poller_tx_custom_parity(const uint8_t* tx_data, size_t tx_bits) {
    (void)tx_data;
    (void)tx_bits;
    return FuriHalNfcErrorNone;
}

FuriHalNfcError furi_hal_nfc_iso14443a_listener_set_col_res_data_ex(
    uint8_t* uid,
    uint8_t uid_len,
    uint8_t* atqa,
    uint8_t sak,
    uint8_t sak_cl1) {
    (void)uid;
    (void)uid_len;
    (void)atqa;
    (void)sak;
    (void)sak_cl1;
    return FuriHalNfcErrorNone;
}

void furi_hal_nfc_iso14443a_listener_set_trace(bool enable, bool raw_rx_parity) {
    (void)enable;
    (void)raw_rx_parity;
}

FuriHalNfcError furi_hal_nfc_iso14443a_listener_tx_custom_parity(
    const uint8_t* tx_data,
    const uint8_t* tx_parity,
    size_t tx_bits) {
    (void)tx_data;
    (void)tx_parity;
    (void)tx_bits;
    return FuriHalNfcErrorNone;
}

FuriHalNfcError furi_hal_nfc_iso15693_listener_tx_sof(void) {
    return FuriHalNfcErrorNone;
}

FuriHalNfcError furi_hal_nfc_felica_listener_set_sensf_res_data(
    const uint8_t* idm,
    const uint8_t idm_len,
    const uint8_t* pmm,
    const uint8_t pmm_len,
    const uint16_t sys_code) {
    (void)idm;
    (void)idm_len;
    (void)pmm;
    (void)pmm_len;
    (void)sys_code;
    return FuriHalNfcErrorNone;
}

/* ---------------- Test cases ---------------- */

typedef enum {
    TrxKindPoller,
    TrxKindShortFrame,
    TrxKindSddFrame,
} TrxKind;

static NfcError invoke_trx(Nfc* nfc, TrxKind kind, const BitBuffer* tx, BitBuffer* rx) {
    switch(kind) {
    case TrxKindPoller:
        return nfc_poller_trx(nfc, tx, rx, 1000);
    case TrxKindShortFrame:
        return nfc_iso14443a_poller_trx_short_frame(nfc, NfcIso14443aShortFrameSensReq, rx, 1000);
    case TrxKindSddFrame:
        return nfc_iso14443a_poller_trx_sdd_frame(nfc, tx, rx, 1000);
    }
    abort();
}

static void check_valid_frame(Nfc* nfc, TrxKind kind, const BitBuffer* tx, size_t rx_bits) {
    BitBuffer* rx = bit_buffer_alloc(16);
    mock_set_rx_frame(rx_bits);

    NfcError err = invoke_trx(nfc, kind, tx, rx);
    assert(err == NfcErrorNone);
    assert(bit_buffer_get_size(rx) == rx_bits);

    size_t rx_bytes = (rx_bits + BITS_IN_BYTE - 1U) / BITS_IN_BYTE;
    if(rx_bytes > 0) {
        assert(memcmp(bit_buffer_get_data(rx), mock_rx_payload, rx_bytes) == 0);
    }

    bit_buffer_free(rx);
}

static void check_oversized_frame(Nfc* nfc, TrxKind kind, const BitBuffer* tx, size_t rx_bits) {
    BitBuffer* rx = bit_buffer_alloc(16);
    const uint8_t sentinel[2] = {0x5A, 0xC3};
    bit_buffer_copy_bytes(rx, sentinel, sizeof(sentinel));

    mock_set_rx_frame(rx_bits);

    NfcError err = invoke_trx(nfc, kind, tx, rx);
    assert(err == NfcErrorInternal);
    /* rx_buffer must remain untouched on capacity rejection */
    assert(bit_buffer_get_size(rx) == sizeof(sentinel) * BITS_IN_BYTE);
    assert(memcmp(bit_buffer_get_data(rx), sentinel, sizeof(sentinel)) == 0);

    bit_buffer_free(rx);
}

typedef struct {
    Nfc* nfc;
    bool ran;
} TestCtx;

static NfcCommand poller_test_callback(NfcEvent event, void* context) {
    TestCtx* ctx = context;
    assert(event.type == NfcEventTypePollerReady);

    BitBuffer* tx = bit_buffer_alloc(16);
    const uint8_t req[2] = {0x06, 0x00};
    bit_buffer_copy_bytes(tx, req, sizeof(req));

    const TrxKind kinds[] = {TrxKindPoller, TrxKindShortFrame, TrxKindSddFrame};
    for(size_t i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++) {
        /* Control: 8-byte RF response into 16-byte BitBuffer */
        check_valid_frame(ctx->nfc, kinds[i], tx, 8 * BITS_IN_BYTE);

        /* Non-byte-aligned valid frame (13 bits) */
        check_valid_frame(ctx->nfc, kinds[i], tx, 13);

        /* Exact capacity boundary: 16 bytes (128 bits) into 16-byte BitBuffer */
        check_valid_frame(ctx->nfc, kinds[i], tx, 16 * BITS_IN_BYTE);

        /* 1 bit over capacity: 129 bits into 16-byte BitBuffer */
        check_oversized_frame(ctx->nfc, kinds[i], tx, 16 * BITS_IN_BYTE + 1);

        /* Oversized: 32-byte RF response into 16-byte BitBuffer (ST25TB size) */
        check_oversized_frame(ctx->nfc, kinds[i], tx, 32 * BITS_IN_BYTE);
    }

    bit_buffer_free(tx);
    ctx->ran = true;
    return NfcCommandStop;
}

int main(void) {
    Nfc* nfc = nfc_alloc();
    nfc_config(nfc, NfcModePoller, NfcTechIso14443a);

    TestCtx ctx = {.nfc = nfc, .ran = false};
    nfc_start(nfc, poller_test_callback, &ctx);
    nfc_stop(nfc);
    nfc_free(nfc);

    assert(ctx.ran);
    printf("nfc_poller_rx_bounds: all assertions passed\n");
    return 0;
}
