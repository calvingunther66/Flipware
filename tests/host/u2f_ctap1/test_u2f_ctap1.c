#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <furi.h>
#include <furi_hal.h>
#include <furi_hal_random.h>
#include <furi_hal_usb_hid_u2f.h>
#include <storage/storage.h>
#include <flipper_format/flipper_format.h>

#include "ctap1/u2f.h"
#include "ctap1/u2f_data.h"
#include "transport/ctaphid.h"

#define TEST_CID                0x01020304UL
#define CTAPHID_CMD_MSG         0x83U
#define CTAPHID_MAX_PAYLOAD_LEN ((HID_U2F_PACKET_LEN - 7U) + 128U * (HID_U2F_PACKET_LEN - 5U))

/* --- Mock Furi / HAL / Storage state --- */

struct Storage {
    int dummy;
};

struct File {
    const uint8_t* data;
    size_t size;
    size_t pos;
    bool open;
};

struct FlipperFormat {
    const char* path;
};

struct FuriThread {
    FuriThreadCallback callback;
    void* context;
};

struct FuriTimer {
    int dummy;
};

FuriHalUsbInterface usb_hid_u2f;

static struct Storage g_storage;
static const uint8_t* g_cert_data = NULL;
static size_t g_cert_size = 0;

static bool g_device_locked = false;
static uint32_t g_persisted_counter = 0;
static uint32_t g_cnt_write_calls = 0;

static uint32_t g_notify_register_count = 0;
static uint32_t g_notify_auth_count = 0;
static uint32_t g_notify_auth_success_count = 0;
static uint32_t g_notify_locked_count = 0;
static uint32_t g_notify_error_count = 0;

/* --- Queued CTAPHID packet transport for driving ctaphid_worker synchronously --- */

#define RX_QUEUE_MAX 32
static uint8_t g_rx_queue[RX_QUEUE_MAX][HID_U2F_PACKET_LEN];
static size_t g_rx_head = 0;
static size_t g_rx_tail = 0;

static uint8_t g_tx_payload[CTAPHID_MAX_PAYLOAD_LEN];
static uint16_t g_tx_expected_len = 0;
static uint16_t g_tx_received_len = 0;
static uint8_t g_tx_cmd = 0;
static uint32_t g_tx_cid = 0;
static bool g_tx_started = false;

static void reset_notify_counts(void) {
    g_notify_register_count = 0;
    g_notify_auth_count = 0;
    g_notify_auth_success_count = 0;
    g_notify_locked_count = 0;
    g_notify_error_count = 0;
}

static void u2f_test_evt_cb(U2fNotifyEvent evt, void* context) {
    UNUSED(context);
    switch(evt) {
    case U2fNotifyRegister:
        g_notify_register_count++;
        break;
    case U2fNotifyAuth:
        g_notify_auth_count++;
        break;
    case U2fNotifyAuthSuccess:
        g_notify_auth_success_count++;
        break;
    case U2fNotifyLocked:
        g_notify_locked_count++;
        break;
    case U2fNotifyError:
        g_notify_error_count++;
        break;
    default:
        break;
    }
}

/* --- Furi thread & timer stubs --- */

FuriThread* furi_thread_alloc_ex(
    const char* name,
    uint32_t stack_size,
    FuriThreadCallback callback,
    void* context) {
    UNUSED(name);
    UNUSED(stack_size);
    FuriThread* t = calloc(1, sizeof(FuriThread));
    assert(t != NULL);
    t->callback = callback;
    t->context = context;
    return t;
}

void furi_thread_start(FuriThread* thread) {
    assert(thread != NULL && thread->callback != NULL);
    thread->callback(thread->context);
}

void furi_thread_join(FuriThread* thread) {
    UNUSED(thread);
}

void furi_thread_free(FuriThread* thread) {
    free(thread);
}

FuriThreadId furi_thread_get_id(FuriThread* thread) {
    return (FuriThreadId)thread;
}

uint32_t furi_thread_flags_set(FuriThreadId thread_id, uint32_t flags) {
    UNUSED(thread_id);
    return flags;
}

uint32_t furi_thread_flags_get(void) {
    return 0;
}

uint32_t furi_thread_flags_clear(uint32_t flags) {
    return flags;
}

uint32_t furi_thread_flags_wait(uint32_t flags, uint32_t options, uint32_t timeout) {
    UNUSED(flags);
    UNUSED(options);
    UNUSED(timeout);
    /* WorkerEvtRequest = (1 << 4), WorkerEvtStop = (1 << 1) in ctaphid.c */
    if(g_rx_head < g_rx_tail) {
        return (1U << 4);
    }
    return (1U << 1);
}

FuriTimer* furi_timer_alloc(FuriTimerCallback func, FuriTimerType type, void* context) {
    UNUSED(func);
    UNUSED(type);
    UNUSED(context);
    return calloc(1, sizeof(FuriTimer));
}

void furi_timer_start(FuriTimer* timer, uint32_t ticks) {
    UNUSED(timer);
    UNUSED(ticks);
}

void furi_timer_stop(FuriTimer* timer) {
    UNUSED(timer);
}

void furi_timer_free(FuriTimer* timer) {
    free(timer);
}

/* --- HAL USB / HID / RTC / Random / Crypto stubs --- */

bool furi_hal_rtc_is_flag_set(FuriHalRtcFlag flag) {
    if(flag == FuriHalRtcFlagLock) {
        return g_device_locked;
    }
    return false;
}

FuriHalUsbInterface* furi_hal_usb_get_config(void) {
    return NULL;
}

bool furi_hal_usb_set_config(FuriHalUsbInterface* new_if, void* ctx) {
    UNUSED(new_if);
    UNUSED(ctx);
    return true;
}

void furi_hal_hid_u2f_set_callback(HidU2fCallback cb, void* ctx) {
    UNUSED(cb);
    UNUSED(ctx);
}

uint32_t furi_hal_hid_u2f_get_request(uint8_t* buff) {
    if(g_rx_head >= g_rx_tail) return 0;
    memcpy(buff, g_rx_queue[g_rx_head++], HID_U2F_PACKET_LEN);
    return HID_U2F_PACKET_LEN;
}

void furi_hal_hid_u2f_send_response(uint8_t* buff, uint32_t len) {
    assert(len == HID_U2F_PACKET_LEN);
    if(!g_tx_started) {
        assert((buff[4] & 0x80U) != 0);
        memcpy(&g_tx_cid, buff, 4);
        g_tx_cmd = buff[4];
        g_tx_expected_len = (uint16_t)(((uint16_t)buff[5] << 8) | buff[6]);
        assert(g_tx_expected_len <= sizeof(g_tx_payload));
        uint16_t chunk = g_tx_expected_len < (HID_U2F_PACKET_LEN - 7U) ?
                             g_tx_expected_len :
                             (uint16_t)(HID_U2F_PACKET_LEN - 7U);
        if(chunk > 0) memcpy(g_tx_payload, &buff[7], chunk);
        g_tx_received_len = chunk;
        g_tx_started = true;
    } else {
        assert((buff[4] & 0x80U) == 0);
        uint16_t remain = (uint16_t)(g_tx_expected_len - g_tx_received_len);
        uint16_t chunk = remain < (HID_U2F_PACKET_LEN - 5U) ? remain :
                                                              (uint16_t)(HID_U2F_PACKET_LEN - 5U);
        if(chunk > 0) memcpy(&g_tx_payload[g_tx_received_len], &buff[5], chunk);
        g_tx_received_len = (uint16_t)(g_tx_received_len + chunk);
    }
}

uint32_t furi_hal_random_get(void) {
    return 0x11223344UL;
}

void furi_hal_random_fill_buf(uint8_t* buf, uint32_t len) {
    for(uint32_t i = 0; i < len; i++) {
        buf[i] = (uint8_t)(0x5AU ^ (i * 17U + 3U));
    }
}

bool furi_hal_crypto_enclave_ensure_key(uint8_t slot) {
    UNUSED(slot);
    return true;
}

bool furi_hal_crypto_enclave_load_key(uint8_t slot, const uint8_t* iv) {
    UNUSED(slot);
    UNUSED(iv);
    return true;
}

void furi_hal_crypto_enclave_unload_key(uint8_t slot) {
    UNUSED(slot);
}

bool furi_hal_crypto_encrypt(const uint8_t* input, uint8_t* output, size_t size) {
    memcpy(output, input, size);
    return true;
}

bool furi_hal_crypto_decrypt(const uint8_t* input, uint8_t* output, size_t size) {
    memcpy(output, input, size);
    return true;
}

/* --- Unused CTAP2 symbols referenced by ctaphid.c --- */

size_t fido2_engine_handle_cbor(
    Fido2Engine* engine,
    const uint8_t* req,
    size_t req_len,
    uint8_t* resp,
    size_t resp_capacity) {
    UNUSED(engine);
    UNUSED(req);
    UNUSED(req_len);
    UNUSED(resp);
    UNUSED(resp_capacity);
    return 0;
}

void fido2_engine_on_usb_connect(Fido2Engine* engine) {
    UNUSED(engine);
}

void fido2_engine_on_usb_disconnect(Fido2Engine* engine) {
    UNUSED(engine);
}

/* --- Storage & FlipperFormat stubs --- */

void* furi_record_open(const char* name) {
    UNUSED(name);
    return &g_storage;
}

void furi_record_close(const char* name) {
    UNUSED(name);
}

File* storage_file_alloc(Storage* storage) {
    UNUSED(storage);
    return calloc(1, sizeof(File));
}

void storage_file_free(File* file) {
    free(file);
}

bool storage_file_open(File* file, const char* path, uint8_t access_mode, uint8_t open_mode) {
    UNUSED(access_mode);
    UNUSED(open_mode);
    file->open = false;
    file->data = NULL;
    file->size = 0;
    file->pos = 0;

    if(strcmp(path, U2F_CERT_FILE) == 0) {
        if(!g_cert_data) return false;
        file->data = g_cert_data;
        file->size = g_cert_size;
        file->open = true;
        return true;
    }

    file->open = true;
    return true;
}

bool storage_file_close(File* file) {
    if(file) file->open = false;
    return true;
}

uint64_t storage_file_size(File* file) {
    return file->open ? (uint64_t)file->size : 0;
}

size_t storage_file_read(File* file, void* buff, size_t bytes_to_read) {
    if(!file->open || !file->data || file->pos >= file->size) return 0;
    size_t avail = file->size - file->pos;
    size_t to_copy = bytes_to_read < avail ? bytes_to_read : avail;
    memcpy(buff, file->data + file->pos, to_copy);
    file->pos += to_copy;
    return to_copy;
}

FuriString* furi_string_alloc(void) {
    return calloc(1, sizeof(FuriString));
}

void furi_string_free(FuriString* s) {
    free(s);
}

const char* furi_string_get_cstr(const FuriString* s) {
    return s->buf;
}

void furi_string_set_str(FuriString* s, const char* str) {
    snprintf(s->buf, sizeof(s->buf), "%s", str);
}

FlipperFormat* flipper_format_file_alloc(Storage* storage) {
    UNUSED(storage);
    return calloc(1, sizeof(FlipperFormat));
}

void flipper_format_free(FlipperFormat* ff) {
    free(ff);
}

bool flipper_format_file_open_always(FlipperFormat* ff, const char* path) {
    ff->path = path;
    return true;
}

bool flipper_format_file_open_existing(FlipperFormat* ff, const char* path) {
    ff->path = path;
    return true;
}

bool flipper_format_write_header_cstr(FlipperFormat* ff, const char* filetype, uint32_t version) {
    UNUSED(ff);
    UNUSED(filetype);
    UNUSED(version);
    return true;
}

bool flipper_format_write_uint32(
    FlipperFormat* ff,
    const char* key,
    const uint32_t* data,
    uint32_t data_size) {
    UNUSED(ff);
    UNUSED(key);
    UNUSED(data);
    UNUSED(data_size);
    return true;
}

bool flipper_format_write_hex(
    FlipperFormat* ff,
    const char* key,
    const uint8_t* data,
    uint32_t data_size) {
    if(strcmp(ff->path, U2F_CNT_FILE) == 0 && strcmp(key, "Data") == 0 && data_size >= 32) {
        memcpy(&g_persisted_counter, data, sizeof(uint32_t));
        g_cnt_write_calls++;
    }
    return true;
}

bool flipper_format_read_header(FlipperFormat* ff, FuriString* filetype, uint32_t* version) {
    if(strcmp(ff->path, U2F_CERT_KEY_FILE) == 0) {
        furi_string_set_str(filetype, "Flipper U2F Certificate Key File");
        *version = 1;
        return true;
    }
    if(strcmp(ff->path, U2F_KEY_FILE) == 0) {
        furi_string_set_str(filetype, "Flipper U2F Device Key File");
        *version = 1;
        return true;
    }
    if(strcmp(ff->path, U2F_CNT_FILE) == 0) {
        furi_string_set_str(filetype, "Flipper U2F Counter File");
        *version = 2;
        return true;
    }
    return false;
}

bool flipper_format_read_uint32(
    FlipperFormat* ff,
    const char* key,
    uint32_t* data,
    uint32_t data_size) {
    UNUSED(ff);
    UNUSED(key);
    if(data_size >= 1) data[0] = 0;
    return true;
}

bool flipper_format_read_hex(FlipperFormat* ff, const char* key, uint8_t* data, uint32_t data_size) {
    memset(data, 0, data_size);
    if(strcmp(key, "Data") == 0) {
        if(strcmp(ff->path, U2F_CNT_FILE) == 0 && data_size >= 32) {
            uint32_t control = 0xAA5500FFU;
            memcpy(data, &g_persisted_counter, sizeof(uint32_t));
            memcpy(data + 28, &control, sizeof(uint32_t));
        } else if(data_size >= 32) {
            data[31] = 0x07;
        }
    }
    return true;
}

/* --- Helpers --- */

static uint8_t* load_file_from_disk(const char* path, size_t* out_size) {
    FILE* f = fopen(path, "rb");
    assert(f != NULL);
    assert(fseek(f, 0, SEEK_END) == 0);
    long sz = ftell(f);
    assert(sz > 0);
    assert(fseek(f, 0, SEEK_SET) == 0);
    uint8_t* buf = malloc((size_t)sz);
    assert(buf != NULL);
    assert(fread(buf, 1, (size_t)sz, f) == (size_t)sz);
    fclose(f);
    *out_size = (size_t)sz;
    return buf;
}

static uint16_t send_ctaphid_msg(
    U2fData* u2f,
    const uint8_t* apdu,
    uint16_t apdu_len,
    uint8_t* out_resp,
    uint16_t* out_resp_len) {
    g_rx_head = 0;
    g_rx_tail = 0;
    g_tx_started = false;
    g_tx_expected_len = 0;
    g_tx_received_len = 0;
    g_tx_cmd = 0;
    g_tx_cid = 0;

    uint32_t cid = TEST_CID;
    uint16_t offset = 0;
    uint16_t chunk = apdu_len < (HID_U2F_PACKET_LEN - 7U) ? apdu_len :
                                                            (uint16_t)(HID_U2F_PACKET_LEN - 7U);

    uint8_t* init_pkt = g_rx_queue[g_rx_tail++];
    memset(init_pkt, 0, HID_U2F_PACKET_LEN);
    memcpy(init_pkt, &cid, 4);
    init_pkt[4] = CTAPHID_CMD_MSG;
    init_pkt[5] = (uint8_t)(apdu_len >> 8);
    init_pkt[6] = (uint8_t)(apdu_len & 0xFFU);
    if(chunk > 0) memcpy(&init_pkt[7], apdu, chunk);
    offset = chunk;

    uint8_t seq = 0;
    while(offset < apdu_len) {
        assert(g_rx_tail < RX_QUEUE_MAX);
        uint8_t* cont_pkt = g_rx_queue[g_rx_tail++];
        memset(cont_pkt, 0, HID_U2F_PACKET_LEN);
        memcpy(cont_pkt, &cid, 4);
        cont_pkt[4] = seq++;
        uint16_t remain = (uint16_t)(apdu_len - offset);
        uint16_t c = remain < (HID_U2F_PACKET_LEN - 5U) ? remain :
                                                          (uint16_t)(HID_U2F_PACKET_LEN - 5U);
        memcpy(&cont_pkt[5], &apdu[offset], c);
        offset = (uint16_t)(offset + c);
    }

    Ctaphid* hid = ctaphid_start(u2f, NULL);
    ctaphid_stop(hid);

    assert(g_tx_started);
    assert(g_tx_cid == TEST_CID);
    assert(g_tx_cmd == CTAPHID_CMD_MSG);
    assert(g_tx_received_len == g_tx_expected_len);
    assert(g_tx_received_len >= 2);

    if(out_resp && out_resp_len) {
        memcpy(out_resp, g_tx_payload, g_tx_received_len);
        *out_resp_len = g_tx_received_len;
    }

    return (uint16_t)(((uint16_t)g_tx_payload[g_tx_received_len - 2] << 8) |
                      g_tx_payload[g_tx_received_len - 1]);
}

/* --- Tests --- */

static void test_ctap1_pin_lock_and_p1_allowlist(void) {
    g_device_locked = false;
    g_persisted_counter = 0;
    g_cnt_write_calls = 0;

    U2fData* u2f = u2f_alloc();
    assert(u2f != NULL);
    u2f_set_event_callback(u2f, u2f_test_evt_cb, NULL);
    assert(u2f_init(u2f) == true);

    uint8_t app_id[32];
    uint8_t challenge[32];
    memset(app_id, 0x22, sizeof(app_id));
    memset(challenge, 0x11, sizeof(challenge));

    /* 1. Register a valid key handle while unlocked with user presence */
    uint8_t reg_apdu[7 + 64];
    memset(reg_apdu, 0, sizeof(reg_apdu));
    reg_apdu[0] = 0x00; /* CLA */
    reg_apdu[1] = 0x01; /* U2F_CMD_REGISTER */
    reg_apdu[2] = 0x03; /* P1 */
    reg_apdu[3] = 0x00; /* P2 */
    reg_apdu[6] = 64; /* Lc */
    memcpy(&reg_apdu[7], challenge, 32);
    memcpy(&reg_apdu[39], app_id, 32);

    uint8_t resp[CTAPHID_MAX_PAYLOAD_LEN];
    uint16_t resp_len = 0;
    reset_notify_counts();
    u2f_confirm_user_present(u2f);
    uint16_t sw_reg = send_ctaphid_msg(u2f, reg_apdu, sizeof(reg_apdu), resp, &resp_len);
    assert(sw_reg == 0x9000);
    assert(resp_len > 131);
    assert(resp[0] == 0x05);
    assert(resp[66] == 64); /* key_handle.len == 64 */
    assert(g_notify_register_count == 1);
    assert(g_notify_locked_count == 0);

    uint8_t valid_kh[65];
    memcpy(valid_kh, &resp[66], sizeof(valid_kh));

    uint8_t auth_apdu[7 + 32 + 32 + 65];
    memset(auth_apdu, 0, sizeof(auth_apdu));
    auth_apdu[0] = 0x00; /* CLA */
    auth_apdu[1] = 0x02; /* U2F_CMD_AUTHENTICATE */
    auth_apdu[3] = 0x00; /* P2 */
    auth_apdu[6] = 32 + 32 + 65; /* Lc */
    memcpy(&auth_apdu[7], challenge, 32);
    memcpy(&auth_apdu[39], app_id, 32);
    memcpy(&auth_apdu[71], valid_kh, sizeof(valid_kh));

    /* 2. Unlocked, p1=0x03 (U2fEnforce) without user presence -> 0x6985, counter unchanged */
    reset_notify_counts();
    auth_apdu[2] = 0x03;
    uint16_t sw_enforce_no_up = send_ctaphid_msg(u2f, auth_apdu, sizeof(auth_apdu), NULL, NULL);
    assert(sw_enforce_no_up == 0x6985);
    assert(g_persisted_counter == 0);
    assert(g_cnt_write_calls == 0);
    assert(g_notify_auth_success_count == 0);

    /* 3. Unlocked, invalid p1=0x00 without user presence -> rejected (0x6A86), no counter increment */
    reset_notify_counts();
    auth_apdu[2] = 0x00;
    uint16_t sw_invalid_p1_00 = send_ctaphid_msg(u2f, auth_apdu, sizeof(auth_apdu), NULL, NULL);
    assert(sw_invalid_p1_00 == 0x6A86);
    assert(g_persisted_counter == 0);
    assert(g_cnt_write_calls == 0);
    assert(g_notify_auth_count == 0);
    assert(g_notify_auth_success_count == 0);

    /* Other invalid P1 values must also be rejected before any UI/crypto/counter work */
    const uint8_t bad_p1s[] = {0x01, 0x02, 0x04, 0x06, 0x09, 0xFF};
    for(size_t i = 0; i < sizeof(bad_p1s); i++) {
        reset_notify_counts();
        auth_apdu[2] = bad_p1s[i];
        uint16_t sw = send_ctaphid_msg(u2f, auth_apdu, sizeof(auth_apdu), NULL, NULL);
        assert(sw == 0x6A86);
        assert(g_persisted_counter == 0);
        assert(g_cnt_write_calls == 0);
        assert(g_notify_auth_count == 0);
        assert(g_notify_auth_success_count == 0);
    }

    /* 4. PIN-locked: p1=0x08 (U2fDontEnforce) must be rejected with 0x6985, no counter increment */
    g_device_locked = true;
    reset_notify_counts();
    auth_apdu[2] = 0x08;
    uint16_t sw_locked_08 = send_ctaphid_msg(u2f, auth_apdu, sizeof(auth_apdu), NULL, NULL);
    assert(sw_locked_08 == 0x6985);
    assert(g_persisted_counter == 0);
    assert(g_cnt_write_calls == 0);
    assert(g_notify_locked_count == 1);
    assert(g_notify_auth_count == 0);
    assert(g_notify_auth_success_count == 0);

    /* 5. PIN-locked: p1=0x07 (U2fCheckOnly) must reject both valid and invalid handles identically */
    reset_notify_counts();
    auth_apdu[2] = 0x07;
    uint16_t sw_locked_07_valid = send_ctaphid_msg(u2f, auth_apdu, sizeof(auth_apdu), NULL, NULL);
    assert(sw_locked_07_valid == 0x6985);
    assert(g_persisted_counter == 0);
    assert(g_notify_locked_count == 1);

    auth_apdu[72] ^= 0xFF; /* corrupt key handle hash */
    reset_notify_counts();
    uint16_t sw_locked_07_bad = send_ctaphid_msg(u2f, auth_apdu, sizeof(auth_apdu), NULL, NULL);
    assert(sw_locked_07_bad == 0x6985);
    assert(g_persisted_counter == 0);
    assert(g_notify_locked_count == 1);
    auth_apdu[72] ^= 0xFF; /* restore valid key handle */

    /* 6. PIN-locked: p1=0x03 (even if user_present was set) and REGISTER must be rejected */
    reset_notify_counts();
    auth_apdu[2] = 0x03;
    u2f_confirm_user_present(u2f);
    uint16_t sw_locked_03 = send_ctaphid_msg(u2f, auth_apdu, sizeof(auth_apdu), NULL, NULL);
    assert(sw_locked_03 == 0x6985);
    assert(g_persisted_counter == 0);
    assert(g_notify_locked_count == 1);
    assert(g_notify_auth_success_count == 0);

    reset_notify_counts();
    u2f_confirm_user_present(u2f);
    uint16_t sw_locked_reg = send_ctaphid_msg(u2f, reg_apdu, sizeof(reg_apdu), NULL, NULL);
    assert(sw_locked_reg == 0x6985);
    assert(g_notify_locked_count == 1);
    assert(g_notify_register_count == 0);

    /* 7. PIN-locked: U2F_CMD_VERSION (0x03) remains allowed (parity with CTAP2 GetInfo) */
    uint8_t ver_apdu[5] = {0x00, 0x03, 0x00, 0x00, 0x00};
    reset_notify_counts();
    uint16_t sw_ver_locked = send_ctaphid_msg(u2f, ver_apdu, sizeof(ver_apdu), resp, &resp_len);
    assert(sw_ver_locked == 0x9000);
    assert(resp_len == 8);
    assert(memcmp(resp, "U2F_V2", 6) == 0);
    assert(g_notify_locked_count == 0);

    /* 8. Unlocked: valid p1=0x03 with user presence, p1=0x08, and p1=0x07 still work normally */
    g_device_locked = false;

    reset_notify_counts();
    auth_apdu[2] = 0x07;
    assert(send_ctaphid_msg(u2f, auth_apdu, sizeof(auth_apdu), NULL, NULL) == 0x6985);
    auth_apdu[72] ^= 0xFF;
    assert(send_ctaphid_msg(u2f, auth_apdu, sizeof(auth_apdu), NULL, NULL) == 0x6A80);
    auth_apdu[72] ^= 0xFF;
    assert(g_persisted_counter == 0);

    reset_notify_counts();
    auth_apdu[2] = 0x03;
    u2f_confirm_user_present(u2f);
    uint16_t sw_auth_ok = send_ctaphid_msg(u2f, auth_apdu, sizeof(auth_apdu), resp, &resp_len);
    assert(sw_auth_ok == 0x9000);
    assert(resp[0] == 0x01); /* user_present flag set */
    assert(g_persisted_counter == 1);
    assert(g_cnt_write_calls == 1);
    assert(g_notify_auth_success_count == 1);

    reset_notify_counts();
    auth_apdu[2] = 0x08;
    uint16_t sw_dont_enforce_ok =
        send_ctaphid_msg(u2f, auth_apdu, sizeof(auth_apdu), resp, &resp_len);
    assert(sw_dont_enforce_ok == 0x9000);
    assert(resp[0] == 0x00); /* user_present flag clear */
    assert(g_persisted_counter == 2);
    assert(g_cnt_write_calls == 2);
    assert(g_notify_auth_success_count == 1);

    u2f_free(u2f);
}

int main(int argc, char** argv) {
    assert(argc == 2);
    uint8_t* stock_cert = load_file_from_disk(argv[1], &g_cert_size);
    g_cert_data = stock_cert;

    test_ctap1_pin_lock_and_p1_allowlist();

    free(stock_cert);
    printf("u2f_ctap1 host tests: ALL PASSED\n");
    return 0;
}
