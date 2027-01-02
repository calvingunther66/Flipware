#include <assert.h>
#include <stdio.h>
#include <string.h>

#include <furi.h>
#include <furi_hal_nfc.h>
#include <furi_hal_resources.h>
#include <nfc/nfc.h>
#include "targets/f7/furi_hal/furi_hal_nfc_i.h"
#include "targets/f7/furi_hal/furi_hal_nfc_tech_i.h"

/* --- ST25R3916 & SPI capture stubs for furi_hal_nfc_iso14443a.c --- */
const FuriHalSpiBusHandle furi_hal_spi_bus_handle_nfc = {.dummy = 0};
const GpioPin gpio_spi_r_mosi = {.pin = 0};

static uint8_t captured_pt_mem[15];
static size_t captured_pt_mem_size = 0;
static uint8_t captured_aux_val = 0;
static uint8_t captured_cmds[16];
static size_t captured_cmd_count = 0;
static uint8_t captured_cleared_reg = 0;
static uint8_t captured_cleared_mask = 0;
static uint32_t captured_irq_mask = 0;
static uint32_t captured_irq_timeout_ms = 0;

static void reset_st25_capture(void) {
    memset(captured_pt_mem, 0xAA, sizeof(captured_pt_mem));
    captured_pt_mem_size = 0;
    captured_aux_val = 0xFF;
    memset(captured_cmds, 0, sizeof(captured_cmds));
    captured_cmd_count = 0;
    captured_cleared_reg = 0;
    captured_cleared_mask = 0;
    captured_irq_mask = 0;
    captured_irq_timeout_ms = 0;
}

void st25r3916_write_reg(const FuriHalSpiBusHandle* handle, uint8_t reg, uint8_t val) {
    (void)handle;
    (void)reg;
    (void)val;
}

void st25r3916_change_reg_bits(
    const FuriHalSpiBusHandle* handle,
    uint8_t reg,
    uint8_t mask,
    uint8_t val) {
    (void)handle;
    (void)mask;
    if(reg == ST25R3916_REG_AUX) {
        captured_aux_val = val;
    }
}

void st25r3916_set_reg_bits(const FuriHalSpiBusHandle* handle, uint8_t reg, uint8_t mask) {
    (void)handle;
    (void)reg;
    (void)mask;
}

void st25r3916_clear_reg_bits(const FuriHalSpiBusHandle* handle, uint8_t reg, uint8_t mask) {
    (void)handle;
    captured_cleared_reg = reg;
    captured_cleared_mask = mask;
}

void st25r3916_direct_cmd(const FuriHalSpiBusHandle* handle, uint8_t cmd) {
    (void)handle;
    if(captured_cmd_count < sizeof(captured_cmds)) {
        captured_cmds[captured_cmd_count++] = cmd;
    }
}

uint32_t st25r3916_get_irq(const FuriHalSpiBusHandle* handle) {
    (void)handle;
    return 0;
}

void st25r3916_mask_irq(const FuriHalSpiBusHandle* handle, uint32_t mask) {
    (void)handle;
    (void)mask;
}

void st25r3916_write_fifo(const FuriHalSpiBusHandle* handle, const uint8_t* data, size_t bits) {
    (void)handle;
    (void)data;
    (void)bits;
}

void st25r3916_write_pta_mem(const FuriHalSpiBusHandle* handle, const uint8_t* data, size_t size) {
    (void)handle;
    assert(size <= sizeof(captured_pt_mem));
    memcpy(captured_pt_mem, data, size);
    captured_pt_mem_size = size;
}

FuriHalNfcEvent furi_hal_nfc_wait_event_common(uint32_t timeout_ms) {
    (void)timeout_ms;
    return 0;
}

FuriHalNfcError furi_hal_nfc_poller_tx_common(
    const FuriHalSpiBusHandle* handle,
    const uint8_t* tx_data,
    size_t tx_bits) {
    (void)handle;
    (void)tx_data;
    (void)tx_bits;
    return FuriHalNfcErrorNone;
}

FuriHalNfcError furi_hal_nfc_common_fifo_tx(
    const FuriHalSpiBusHandle* handle,
    const uint8_t* tx_data,
    size_t tx_bits) {
    (void)handle;
    (void)tx_data;
    (void)tx_bits;
    return FuriHalNfcErrorNone;
}

FuriHalNfcError furi_hal_nfc_common_fifo_rx(
    const FuriHalSpiBusHandle* handle,
    uint8_t* rx_data,
    size_t rx_data_size,
    size_t* rx_bits) {
    (void)handle;
    (void)rx_data;
    (void)rx_data_size;
    *rx_bits = 0;
    return FuriHalNfcErrorNone;
}

bool furi_hal_nfc_event_wait_for_specific_irq(
    const FuriHalSpiBusHandle* handle,
    uint32_t mask,
    uint32_t timeout_ms) {
    (void)handle;
    captured_irq_mask = mask;
    captured_irq_timeout_ms = timeout_ms;
    return true;
}

/* --- FuriThread and FuriHalNfc stubs for lib/nfc/nfc.c --- */
typedef struct FuriThread {
    int dummy;
} FuriThread;

typedef int32_t (*FuriThreadCallback)(void* context);
typedef enum {
    FuriThreadPriorityHighest = 0,
} FuriThreadPriority;

static FuriThread* furi_thread_alloc(void) {
    return calloc(1, sizeof(FuriThread));
}
static void furi_thread_free(FuriThread* t) {
    free(t);
}
static void furi_thread_set_name(FuriThread* t, const char* name) {
    (void)t;
    (void)name;
}
static void furi_thread_set_context(FuriThread* t, void* ctx) {
    (void)t;
    (void)ctx;
}
static void furi_thread_set_priority(FuriThread* t, FuriThreadPriority p) {
    (void)t;
    (void)p;
}
static void furi_thread_set_stack_size(FuriThread* t, size_t s) {
    (void)t;
    (void)s;
}
static void furi_thread_set_callback(FuriThread* t, FuriThreadCallback cb) {
    (void)t;
    (void)cb;
}
static void furi_thread_start(FuriThread* t) {
    (void)t;
}
static void furi_thread_join(FuriThread* t) {
    (void)t;
}
static void furi_delay_ms(uint32_t ms) {
    (void)ms;
}

static FuriHalNfcEvent stub_events[16];
static size_t stub_event_count = 0;
static size_t stub_event_idx = 0;

static int hal_sleep_calls = 0;
static int hal_idle_calls = 0;
static int hal_enable_rx_calls = 0;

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
FuriHalNfcEvent furi_hal_nfc_poller_wait_event(uint32_t timeout_ms) {
    (void)timeout_ms;
    return 0;
}
FuriHalNfcEvent furi_hal_nfc_listener_wait_event(uint32_t timeout_ms) {
    (void)timeout_ms;
    assert(stub_event_idx < stub_event_count);
    return stub_events[stub_event_idx++];
}
FuriHalNfcError furi_hal_nfc_poller_tx(const uint8_t* tx_data, size_t tx_bits) {
    (void)tx_data;
    (void)tx_bits;
    return FuriHalNfcErrorNone;
}
FuriHalNfcError furi_hal_nfc_poller_rx(uint8_t* rx_data, size_t rx_data_size, size_t* rx_bits) {
    (void)rx_data;
    (void)rx_data_size;
    *rx_bits = 0;
    return FuriHalNfcErrorNone;
}
FuriHalNfcError furi_hal_nfc_listener_tx(const uint8_t* tx_data, size_t tx_bits) {
    (void)tx_data;
    (void)tx_bits;
    return FuriHalNfcErrorNone;
}
FuriHalNfcError furi_hal_nfc_listener_rx(uint8_t* rx_data, size_t rx_data_size, size_t* rx_bits) {
    (void)rx_data_size;
    rx_data[0] = 0x50;
    rx_data[1] = 0x00;
    *rx_bits = 16;
    return FuriHalNfcErrorNone;
}
FuriHalNfcError furi_hal_nfc_listener_sleep(void) {
    hal_sleep_calls++;
    return FuriHalNfcErrorNone;
}
FuriHalNfcError furi_hal_nfc_listener_idle(void) {
    hal_idle_calls++;
    return FuriHalNfcErrorNone;
}
FuriHalNfcError furi_hal_nfc_listener_enable_rx(void) {
    hal_enable_rx_calls++;
    return FuriHalNfcErrorNone;
}
FuriHalNfcError furi_hal_nfc_trx_reset(void) {
    return FuriHalNfcErrorNone;
}
FuriHalNfcError furi_hal_nfc_event_start(void) {
    return FuriHalNfcErrorNone;
}
FuriHalNfcError furi_hal_nfc_abort(void) {
    return FuriHalNfcErrorNone;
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
bool furi_hal_nfc_timer_block_tx_is_running(void) {
    return false;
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

/* Pull in real production nfc.c so we can directly exercise static nfc_worker_listener */
#include "lib/nfc/nfc.c"

extern const FuriHalNfcTechBase furi_hal_nfc_iso14443a;

static NfcCommand scripted_returns[16];
static size_t scripted_return_idx = 0;

static NfcCommand worker_test_callback(NfcEvent event, void* context) {
    (void)context;
    if(event.type == NfcEventTypeRxEnd) {
        return scripted_returns[scripted_return_idx++];
    }
    return NfcCommandContinue;
}

static void test_nfc_command_abi_enum_values(void) {
    assert(NfcCommandContinue == 0);
    assert(NfcCommandReset == 1);
    assert(NfcCommandStop == 2);
    assert(NfcCommandSleep == 3);
    assert(NfcCommandHalt == 4);
}

static void test_hal_col_res_pt_memory(void) {
    uint8_t uid4[4] = {0x11, 0x22, 0x33, 0x44};
    uint8_t uid7[7] = {0x04, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
    uint8_t atqa[2] = {0x44, 0x03};

    /* 1. 4-byte UID via legacy 4-arg API preserves sak & ~0x04 */
    reset_st25_capture();
    assert(
        furi_hal_nfc_iso14443a_listener_set_col_res_data(uid4, 4, atqa, 0x08) ==
        FuriHalNfcErrorNone);
    assert(captured_aux_val == ST25R3916_REG_AUX_nfc_id_4bytes);
    assert(captured_pt_mem_size == 15);
    assert(memcmp(captured_pt_mem, uid4, 4) == 0);
    assert(captured_pt_mem[10] == 0x44 && captured_pt_mem[11] == 0x03);
    assert(captured_pt_mem[12] == 0x08);
    assert(captured_pt_mem[13] == 0x08);
    assert(captured_pt_mem[14] == 0x08);

    /* 2. 7-byte UID via legacy 4-arg API defaults CL1 SAK to 0x04 (Ultralight / non-4A) */
    reset_st25_capture();
    assert(
        furi_hal_nfc_iso14443a_listener_set_col_res_data(uid7, 7, atqa, 0x00) ==
        FuriHalNfcErrorNone);
    assert(captured_aux_val == ST25R3916_REG_AUX_nfc_id_7bytes);
    assert(memcmp(captured_pt_mem, uid7, 7) == 0);
    assert(captured_pt_mem[12] == 0x04);
    assert(captured_pt_mem[13] == 0x00);
    assert(captured_pt_mem[14] == 0x00);

    /* 3. 7-byte UID DESFire via _ex API sets CL1 SAK 0x24 and CL2 SAK 0x20 */
    reset_st25_capture();
    assert(
        furi_hal_nfc_iso14443a_listener_set_col_res_data_ex(uid7, 7, atqa, 0x20, 0x24) ==
        FuriHalNfcErrorNone);
    assert(captured_pt_mem[12] == 0x24);
    assert(captured_pt_mem[13] == 0x20);
    assert(captured_pt_mem[14] == 0x20);

    /* 4. Custom CL1 SAK forces cascade bit (0x04) set for 7-byte UID */
    reset_st25_capture();
    assert(
        furi_hal_nfc_iso14443a_listener_set_col_res_data_ex(uid7, 7, atqa, 0x20, 0x20) ==
        FuriHalNfcErrorNone);
    assert(captured_pt_mem[12] == 0x24);
    assert(captured_pt_mem[13] == 0x20);

    /* 5. Custom CL1 SAK override to 0x04 for non-NXP 7-byte 4A card */
    reset_st25_capture();
    assert(
        furi_hal_nfc_iso14443a_listener_set_col_res_data_ex(uid7, 7, atqa, 0x20, 0x04) ==
        FuriHalNfcErrorNone);
    assert(captured_pt_mem[12] == 0x04);
    assert(captured_pt_mem[13] == 0x20);

    /* 6. 4-byte UID via _ex API ignores sak_cl1 and strips cascade bit from sak */
    reset_st25_capture();
    assert(
        furi_hal_nfc_iso14443a_listener_set_col_res_data_ex(uid4, 4, atqa, 0x24, 0x24) ==
        FuriHalNfcErrorNone);
    assert(captured_pt_mem[12] == 0x20);
    assert(captured_pt_mem[13] == 0x20);
}

static void test_hal_sleep_vs_idle_cmds(void) {
    reset_st25_capture();
    assert(
        furi_hal_nfc_iso14443a.listener.sleep(&furi_hal_spi_bus_handle_nfc) ==
        FuriHalNfcErrorNone);
    assert(captured_cleared_reg == ST25R3916_REG_PASSIVE_TARGET);
    assert(captured_cleared_mask == ST25R3916_REG_PASSIVE_TARGET_d_106_ac_a);
    assert(captured_cmd_count == 2);
    assert(captured_cmds[0] == ST25R3916_CMD_STOP);
    assert(captured_cmds[1] == ST25R3916_CMD_GOTO_SLEEP);

    reset_st25_capture();
    assert(
        furi_hal_nfc_iso14443a.listener.idle(&furi_hal_spi_bus_handle_nfc) == FuriHalNfcErrorNone);
    assert(captured_cmd_count == 2);
    assert(captured_cmds[0] == ST25R3916_CMD_STOP);
    assert(captured_cmds[1] == ST25R3916_CMD_GOTO_SENSE);
}

static void test_nfc_worker_listener_command_routing(void) {
    Nfc* nfc = nfc_alloc();
    nfc_config(nfc, NfcModeListener, NfcTechIso14443a);
    nfc->callback = worker_test_callback;
    nfc->context = NULL;

    hal_sleep_calls = 0;
    hal_idle_calls = 0;
    hal_enable_rx_calls = 0;

    /* Sequence:
     * 1. RxEnd -> callback returns NfcCommandHalt  -> must call listener_sleep()
     * 2. RxEnd -> callback returns NfcCommandSleep -> must call listener_idle()
     * 3. RxEnd -> callback returns NfcCommandReset -> must call listener_enable_rx()
     * 4. FieldOff                                  -> must call listener_idle()
     * 5. RxEnd -> callback returns NfcCommandStop  -> exits loop
     */
    stub_events[0] = FuriHalNfcEventRxEnd;
    stub_events[1] = FuriHalNfcEventRxEnd;
    stub_events[2] = FuriHalNfcEventRxEnd;
    stub_events[3] = FuriHalNfcEventFieldOff;
    stub_events[4] = FuriHalNfcEventRxEnd;
    stub_event_count = 5;
    stub_event_idx = 0;

    scripted_returns[0] = NfcCommandHalt;
    scripted_returns[1] = NfcCommandSleep;
    scripted_returns[2] = NfcCommandReset;
    scripted_returns[3] = NfcCommandStop;
    scripted_return_idx = 0;

    assert(nfc_worker_listener(nfc) == 0);
    assert(hal_sleep_calls == 1);
    assert(hal_idle_calls == 2);
    assert(hal_enable_rx_calls == 1);

    /* Verify transport-layer col_res_data_ex forwards to HAL */
    uint8_t uid7[7] = {0x04, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF};
    uint8_t atqa[2] = {0x44, 0x03};
    reset_st25_capture();
    assert(
        nfc_iso14443a_listener_set_col_res_data_ex(nfc, uid7, 7, atqa, 0x20, 0x24) ==
        NfcErrorNone);
    assert(captured_pt_mem[12] == 0x24);
    assert(captured_pt_mem[13] == 0x20);

    nfc->state = NfcStateIdle;
    nfc_free(nfc);
}

static void test_hal_listener_tx_timeout_scaling(void) {
    const uint8_t dummy_buf[258] = {0};

    /* 0 bits -> base 10 ms */
    reset_st25_capture();
    assert(
        furi_hal_nfc_iso14443a.listener.tx(&furi_hal_spi_bus_handle_nfc, dummy_buf, 0) ==
        FuriHalNfcErrorNone);
    assert(captured_irq_mask == ST25R3916_IRQ_MASK_TXE);
    assert(captured_irq_timeout_ms == 10U);

    /* Non-byte-aligned 4-bit ACK/NAK -> 1 ms + 10 ms = 11 ms */
    reset_st25_capture();
    assert(
        furi_hal_nfc_iso14443a.listener.tx(&furi_hal_spi_bus_handle_nfc, dummy_buf, 4) ==
        FuriHalNfcErrorNone);
    assert(captured_irq_timeout_ms == 11U);

    /* 7-bit short frame -> 11 ms */
    assert(furi_hal_nfc_iso14443a_listener_tx_timeout_ms(7) == 11U);

    /* 2-byte frame (16 bits) -> 11 ms */
    assert(furi_hal_nfc_iso14443a_listener_tx_timeout_ms(16) == 11U);

    /* 117 bytes (936 bits -> 1053 on-air bits -> 10 ms + 10 ms = 20 ms) */
    assert(furi_hal_nfc_iso14443a_listener_tx_timeout_ms(117U * 8U) == 20U);

    /* 118 bytes (944 bits -> 1062 on-air bits -> 11 ms + 10 ms = 21 ms) */
    assert(furi_hal_nfc_iso14443a_listener_tx_timeout_ms(118U * 8U) == 21U);

    /* 258-byte frame (256-byte FAST_READ + 2-byte CRC -> 2322 on-air bits -> 22 ms + 10 ms = 32 ms) */
    reset_st25_capture();
    assert(
        furi_hal_nfc_iso14443a.listener.tx(&furi_hal_spi_bus_handle_nfc, dummy_buf, 258U * 8U) ==
        FuriHalNfcErrorNone);
    assert(captured_irq_mask == ST25R3916_IRQ_MASK_TXE);
    assert(captured_irq_timeout_ms == 32U);

    /* Overflow guard: SIZE_MAX must clamp to UINT32_MAX without UB */
    assert(furi_hal_nfc_iso14443a_listener_tx_timeout_ms(SIZE_MAX) == UINT32_MAX);
}

int main(void) {
    test_nfc_command_abi_enum_values();
    test_hal_col_res_pt_memory();
    test_hal_sleep_vs_idle_cmds();
    test_hal_listener_tx_timeout_scaling();
    test_nfc_worker_listener_command_routing();
    printf("PASS: test_hal_transport\n");
    return 0;
}
