/* Host regression test for BitBuffer custom-parity capacity checks and NFC poller RX bounds. */

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include <furi/furi.h>
#include <furi_hal_nfc.h>
#include <nfc/nfc.h>
#include <toolbox/bit_buffer.h>

/* ---- Minimal FuriThread and delay stubs ---- */

struct FuriThread {
    FuriThreadCallback callback;
    void* context;
};

FuriThread* furi_thread_alloc(void) {
    FuriThread* thread = calloc(1, sizeof(FuriThread));
    furi_check(thread);
    return thread;
}

void furi_thread_free(FuriThread* thread) {
    free(thread);
}

void furi_thread_set_name(FuriThread* thread, const char* name) {
    UNUSED(thread);
    UNUSED(name);
}

void furi_thread_set_context(FuriThread* thread, void* context) {
    thread->context = context;
}

void furi_thread_set_priority(FuriThread* thread, FuriThreadPriority priority) {
    UNUSED(thread);
    UNUSED(priority);
}

void furi_thread_set_stack_size(FuriThread* thread, size_t stack_size) {
    UNUSED(thread);
    UNUSED(stack_size);
}

void furi_thread_set_callback(FuriThread* thread, FuriThreadCallback callback) {
    thread->callback = callback;
}

void furi_thread_start(FuriThread* thread) {
    if(thread->callback) {
        thread->callback(thread->context);
    }
}

void furi_thread_join(FuriThread* thread) {
    UNUSED(thread);
}

void furi_delay_ms(uint32_t milliseconds) {
    UNUSED(milliseconds);
}

/* ---- Minimal NFC HAL mock ---- */

typedef struct {
    uint8_t rx_data[256];
    size_t rx_bits;
    FuriHalNfcError rx_error;
    size_t wait_step;
} MockHalState;

static MockHalState g_hal = {0};

static void mock_hal_set_rx(const uint8_t* data, size_t size_bytes, size_t rx_bits) {
    memset(g_hal.rx_data, 0, sizeof(g_hal.rx_data));
    if(data && size_bytes > 0) {
        furi_check(size_bytes <= sizeof(g_hal.rx_data));
        memcpy(g_hal.rx_data, data, size_bytes);
    }
    g_hal.rx_bits = rx_bits;
    g_hal.rx_error = FuriHalNfcErrorNone;
    g_hal.wait_step = 0;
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
    UNUSED(mode);
    UNUSED(tech);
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

FuriHalNfcError furi_hal_nfc_trx_reset(void) {
    g_hal.wait_step = 0;
    return FuriHalNfcErrorNone;
}

FuriHalNfcError furi_hal_nfc_abort(void) {
    return FuriHalNfcErrorNone;
}

bool furi_hal_nfc_timer_block_tx_is_running(void) {
    return false;
}

void furi_hal_nfc_timer_block_tx_start(uint32_t time_fc) {
    UNUSED(time_fc);
}

void furi_hal_nfc_timer_block_tx_start_us(uint32_t time_us) {
    UNUSED(time_us);
}

void furi_hal_nfc_timer_block_tx_stop(void) {
}

void furi_hal_nfc_timer_fwt_start(uint32_t time_fc) {
    UNUSED(time_fc);
}

void furi_hal_nfc_timer_fwt_stop(void) {
}

FuriHalNfcEvent furi_hal_nfc_poller_wait_event(uint32_t timeout_ms) {
    UNUSED(timeout_ms);
    if(g_hal.wait_step == 0) {
        g_hal.wait_step++;
        return FuriHalNfcEventTxEnd;
    } else if(g_hal.wait_step == 1) {
        g_hal.wait_step++;
        return FuriHalNfcEventRxStart;
    }
    return FuriHalNfcEventRxEnd;
}

FuriHalNfcEvent furi_hal_nfc_listener_wait_event(uint32_t timeout_ms) {
    UNUSED(timeout_ms);
    return FuriHalNfcEventAbortRequest;
}

FuriHalNfcError furi_hal_nfc_poller_tx(const uint8_t* tx_data, size_t tx_bits) {
    UNUSED(tx_data);
    UNUSED(tx_bits);
    return FuriHalNfcErrorNone;
}

FuriHalNfcError furi_hal_nfc_poller_rx(uint8_t* rx_data, size_t rx_data_size, size_t* rx_bits) {
    if(g_hal.rx_error != FuriHalNfcErrorNone) {
        return g_hal.rx_error;
    }
    size_t copy_bytes = (g_hal.rx_bits + 7) / 8;
    furi_check(copy_bytes <= rx_data_size);
    if(copy_bytes > 0) {
        memcpy(rx_data, g_hal.rx_data, copy_bytes);
    }
    *rx_bits = g_hal.rx_bits;
    return FuriHalNfcErrorNone;
}

FuriHalNfcError furi_hal_nfc_listener_tx(const uint8_t* tx_data, size_t tx_bits) {
    UNUSED(tx_data);
    UNUSED(tx_bits);
    return FuriHalNfcErrorNone;
}

FuriHalNfcError furi_hal_nfc_listener_rx(uint8_t* rx_data, size_t rx_data_size, size_t* rx_bits) {
    UNUSED(rx_data);
    UNUSED(rx_data_size);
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

FuriHalNfcError
    furi_hal_nfc_iso14443a_poller_tx_custom_parity(const uint8_t* tx_data, size_t tx_bits) {
    UNUSED(tx_data);
    UNUSED(tx_bits);
    return FuriHalNfcErrorNone;
}

FuriHalNfcError furi_hal_nfc_iso14443a_poller_trx_short_frame(FuriHalNfcaShortFrame frame) {
    UNUSED(frame);
    return FuriHalNfcErrorNone;
}

FuriHalNfcError furi_hal_nfc_iso14443a_tx_sdd_frame(const uint8_t* tx_data, size_t tx_bits) {
    UNUSED(tx_data);
    UNUSED(tx_bits);
    return FuriHalNfcErrorNone;
}

FuriHalNfcError furi_hal_nfc_iso14443a_listener_set_col_res_data_ex(
    uint8_t* uid,
    uint8_t uid_len,
    uint8_t* atqa,
    uint8_t sak,
    uint8_t sak_cl1) {
    UNUSED(uid);
    UNUSED(uid_len);
    UNUSED(atqa);
    UNUSED(sak);
    UNUSED(sak_cl1);
    return FuriHalNfcErrorNone;
}

void furi_hal_nfc_iso14443a_listener_set_trace(bool enable, bool raw_rx_parity) {
    UNUSED(enable);
    UNUSED(raw_rx_parity);
}

FuriHalNfcError furi_hal_nfc_iso14443a_listener_tx_custom_parity(
    const uint8_t* tx_data,
    const uint8_t* tx_parity,
    size_t tx_bits) {
    UNUSED(tx_data);
    UNUSED(tx_parity);
    UNUSED(tx_bits);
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
    UNUSED(idm);
    UNUSED(idm_len);
    UNUSED(pmm);
    UNUSED(pmm_len);
    UNUSED(sys_code);
    return FuriHalNfcErrorNone;
}

/* ---- Helpers ---- */

static void pack_custom_parity_frame(
    size_t symbol_count,
    uint8_t* out_encoded,
    size_t out_capacity,
    size_t* out_bits,
    uint8_t* out_expected_data,
    uint8_t* out_expected_parity) {
    BitBuffer* src = bit_buffer_alloc(symbol_count);
    bit_buffer_set_size_bytes(src, symbol_count);
    for(size_t i = 0; i < symbol_count; i++) {
        uint8_t byte_val = (uint8_t)((i * 37U + 0x13U) & 0xFFU);
        bool parity_bit = ((i % 3U) == 0U);
        bit_buffer_set_byte_with_parity(src, i, byte_val, parity_bit);
        if(out_expected_data) {
            out_expected_data[i] = byte_val;
        }
        if(out_expected_parity) {
            if((i % 8U) == 0U) {
                out_expected_parity[i / 8U] = 0;
            }
            if(parity_bit) {
                out_expected_parity[i / 8U] |= (uint8_t)(1U << (i % 8U));
            }
        }
    }
    memset(out_encoded, 0, out_capacity);
    bit_buffer_write_bytes_with_parity(src, out_encoded, out_capacity, out_bits);
    furi_check(*out_bits == symbol_count * 9U);
    bit_buffer_free(src);
}

/* ---- Direct BitBuffer tests ---- */

static void test_bit_buffer_copy_bytes_with_parity_zero_bits(void) {
    BitBuffer* buf = bit_buffer_alloc(8);
    bit_buffer_append_byte(buf, 0xAA);
    furi_check(bit_buffer_get_size(buf) == 8);

    /* One-past-the-end heap pointer: dereferencing data[0] would trigger ASan. */
    uint8_t* one_byte = malloc(1);
    furi_check(one_byte);
    bit_buffer_copy_bytes_with_parity(buf, one_byte + 1, 0);
    furi_check(bit_buffer_get_size(buf) == 0);

    free(one_byte);
    bit_buffer_free(buf);
}

static void test_bit_buffer_copy_bytes_with_parity_short_frame(void) {
    BitBuffer* buf = bit_buffer_alloc(1);
    const uint8_t ack = 0x0A;
    bit_buffer_copy_bytes_with_parity(buf, &ack, 4);
    furi_check(bit_buffer_get_size(buf) == 4);
    furi_check(bit_buffer_get_byte(buf, 0) == 0x0A);
    bit_buffer_free(buf);
}

static void test_bit_buffer_copy_bytes_with_parity_exact_64_symbols(void) {
    uint8_t encoded[80];
    uint8_t expected_data[64];
    uint8_t expected_parity[8];
    size_t encoded_bits = 0;

    pack_custom_parity_frame(
        64, encoded, sizeof(encoded), &encoded_bits, expected_data, expected_parity);

    BitBuffer* rx = bit_buffer_alloc(64);
    bit_buffer_copy_bytes_with_parity(rx, encoded, encoded_bits);

    furi_check(bit_buffer_get_size(rx) == 64U * 8U);
    furi_check(memcmp(bit_buffer_get_data(rx), expected_data, 64) == 0);
    furi_check(memcmp(bit_buffer_get_parity(rx), expected_parity, 8) == 0);

    bit_buffer_free(rx);
}

static void test_bit_buffer_copy_bytes_with_parity_overflow_aborts(void) {
    uint8_t encoded[80];
    size_t encoded_bits = 0;
    pack_custom_parity_frame(65, encoded, sizeof(encoded), &encoded_bits, NULL, NULL);
    furi_check(encoded_bits == 65U * 9U);

    fflush(NULL);
    pid_t pid = fork();
    furi_check(pid >= 0);

    if(pid == 0) {
        /* Silence expected furi_check stderr message in child. */
        if(!freopen("/dev/null", "w", stderr)) {
            _exit(2);
        }
        BitBuffer* rx = bit_buffer_alloc(64);
        bit_buffer_copy_bytes_with_parity(rx, encoded, encoded_bits);
        /* Must not reach here. */
        bit_buffer_free(rx);
        _exit(0);
    }

    int status = 0;
    furi_check(waitpid(pid, &status, 0) == pid);
    /* furi_check calls abort() -> SIGABRT; ASan overflow would exit non-zero instead. */
    furi_check(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT);
}

/* ---- NFC poller RX tests ---- */

typedef struct {
    Nfc* nfc;
    bool ran;
} PollerTestCtx;

static NfcCommand poller_test_callback(NfcEvent event, void* context) {
    PollerTestCtx* ctx = context;
    if(event.type != NfcEventTypePollerReady) {
        return NfcCommandContinue;
    }

    BitBuffer* tx = bit_buffer_alloc(16);
    bit_buffer_set_size_bytes(tx, 2);
    bit_buffer_set_byte_with_parity(tx, 0, 0x60, true);
    bit_buffer_set_byte_with_parity(tx, 1, 0x00, false);

    /* 1. Custom parity: exact 64 symbols (576 bits) into 64-byte BitBuffer succeeds. */
    {
        uint8_t encoded[80];
        uint8_t expected_data[64];
        uint8_t expected_parity[8];
        size_t encoded_bits = 0;
        pack_custom_parity_frame(
            64, encoded, sizeof(encoded), &encoded_bits, expected_data, expected_parity);

        mock_hal_set_rx(encoded, (encoded_bits + 7) / 8, encoded_bits);
        BitBuffer* rx = bit_buffer_alloc(64);
        NfcError err = nfc_iso14443a_poller_trx_custom_parity(ctx->nfc, tx, rx, 1000);
        furi_check(err == NfcErrorNone);
        furi_check(bit_buffer_get_size(rx) == 64U * 8U);
        furi_check(memcmp(bit_buffer_get_data(rx), expected_data, 64) == 0);
        furi_check(memcmp(bit_buffer_get_parity(rx), expected_parity, 8) == 0);
        bit_buffer_free(rx);
    }

    /* 2. Custom parity: 65 symbols (585 bits, 74 zero bytes) into 64-byte BitBuffer rejected. */
    {
        uint8_t zeros[74] = {0};
        mock_hal_set_rx(zeros, sizeof(zeros), 65U * 9U);
        BitBuffer* rx = bit_buffer_alloc(64);
        NfcError err = nfc_iso14443a_poller_trx_custom_parity(ctx->nfc, tx, rx, 1000);
        furi_check(err == NfcErrorInternal);
        furi_check(bit_buffer_get_size(rx) == 0);
        bit_buffer_free(rx);
    }

    /* 3. Custom parity: misaligned frame (10 bits) returns NfcErrorDataFormat. */
    {
        uint8_t raw[2] = {0x55, 0x03};
        mock_hal_set_rx(raw, sizeof(raw), 10);
        BitBuffer* rx = bit_buffer_alloc(64);
        NfcError err = nfc_iso14443a_poller_trx_custom_parity(ctx->nfc, tx, rx, 1000);
        furi_check(err == NfcErrorDataFormat);
        bit_buffer_free(rx);
    }

    /* 4. Custom parity: short 4-bit ACK frame succeeds. */
    {
        uint8_t ack[1] = {0x0A};
        mock_hal_set_rx(ack, sizeof(ack), 4);
        BitBuffer* rx = bit_buffer_alloc(64);
        NfcError err = nfc_iso14443a_poller_trx_custom_parity(ctx->nfc, tx, rx, 1000);
        furi_check(err == NfcErrorNone);
        furi_check(bit_buffer_get_size(rx) == 4);
        furi_check(bit_buffer_get_byte(rx, 0) == 0x0A);
        bit_buffer_free(rx);
    }

    /* 5. Custom parity: 0-bit frame succeeds cleanly. */
    {
        mock_hal_set_rx(NULL, 0, 0);
        BitBuffer* rx = bit_buffer_alloc(64);
        NfcError err = nfc_iso14443a_poller_trx_custom_parity(ctx->nfc, tx, rx, 1000);
        furi_check(err == NfcErrorNone);
        furi_check(bit_buffer_get_size(rx) == 0);
        bit_buffer_free(rx);
    }

    /* 6. Sibling nfc_poller_trx: exact fit succeeds, +1 bit and +8 bits rejected. */
    {
        uint8_t payload[65];
        for(size_t i = 0; i < sizeof(payload); i++) {
            payload[i] = (uint8_t)(i ^ 0x5AU);
        }

        BitBuffer* rx = bit_buffer_alloc(64);
        mock_hal_set_rx(payload, 64, 64U * 8U);
        furi_check(nfc_poller_trx(ctx->nfc, tx, rx, 1000) == NfcErrorNone);
        furi_check(bit_buffer_get_size(rx) == 64U * 8U);
        furi_check(memcmp(bit_buffer_get_data(rx), payload, 64) == 0);

        bit_buffer_reset(rx);
        mock_hal_set_rx(payload, 65, 64U * 8U + 1U);
        furi_check(nfc_poller_trx(ctx->nfc, tx, rx, 1000) == NfcErrorInternal);
        furi_check(bit_buffer_get_size(rx) == 0);

        mock_hal_set_rx(payload, 65, 65U * 8U);
        furi_check(nfc_poller_trx(ctx->nfc, tx, rx, 1000) == NfcErrorInternal);
        furi_check(bit_buffer_get_size(rx) == 0);
        bit_buffer_free(rx);
    }

    /* 7. Sibling nfc_iso14443a_poller_trx_short_frame: exact fit succeeds, overflow rejected. */
    {
        uint8_t atqa[3] = {0x04, 0x00, 0xFF};
        BitBuffer* rx = bit_buffer_alloc(2);

        mock_hal_set_rx(atqa, 2, 16);
        furi_check(
            nfc_iso14443a_poller_trx_short_frame(
                ctx->nfc, NfcIso14443aShortFrameSensReq, rx, 1000) == NfcErrorNone);
        furi_check(bit_buffer_get_size(rx) == 16);
        furi_check(memcmp(bit_buffer_get_data(rx), atqa, 2) == 0);

        bit_buffer_reset(rx);
        mock_hal_set_rx(atqa, 3, 17);
        furi_check(
            nfc_iso14443a_poller_trx_short_frame(
                ctx->nfc, NfcIso14443aShortFrameSensReq, rx, 1000) == NfcErrorInternal);
        furi_check(bit_buffer_get_size(rx) == 0);
        bit_buffer_free(rx);
    }

    /* 8. Sibling nfc_iso14443a_poller_trx_sdd_frame: exact fit succeeds, overflow rejected. */
    {
        uint8_t sdd[6] = {0x01, 0x02, 0x03, 0x04, 0x04, 0x99};
        BitBuffer* rx = bit_buffer_alloc(5);

        mock_hal_set_rx(sdd, 5, 40);
        furi_check(nfc_iso14443a_poller_trx_sdd_frame(ctx->nfc, tx, rx, 1000) == NfcErrorNone);
        furi_check(bit_buffer_get_size(rx) == 40);
        furi_check(memcmp(bit_buffer_get_data(rx), sdd, 5) == 0);

        bit_buffer_reset(rx);
        mock_hal_set_rx(sdd, 6, 41);
        furi_check(nfc_iso14443a_poller_trx_sdd_frame(ctx->nfc, tx, rx, 1000) == NfcErrorInternal);
        furi_check(bit_buffer_get_size(rx) == 0);
        bit_buffer_free(rx);
    }

    bit_buffer_free(tx);
    ctx->ran = true;
    return NfcCommandStop;
}

static void test_nfc_poller_rx_paths(void) {
    Nfc* nfc = nfc_alloc();
    nfc_config(nfc, NfcModePoller, NfcTechIso14443a);

    PollerTestCtx ctx = {.nfc = nfc, .ran = false};
    nfc_start(nfc, poller_test_callback, &ctx);
    nfc_stop(nfc);
    nfc_free(nfc);

    furi_check(ctx.ran);
}

int main(void) {
    test_bit_buffer_copy_bytes_with_parity_zero_bits();
    test_bit_buffer_copy_bytes_with_parity_short_frame();
    test_bit_buffer_copy_bytes_with_parity_exact_64_symbols();
    test_bit_buffer_copy_bytes_with_parity_overflow_aborts();
    test_nfc_poller_rx_paths();

    printf("nfc_rx_capacity: all tests passed\n");
    return 0;
}
