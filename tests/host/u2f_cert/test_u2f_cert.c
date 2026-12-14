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

#define CTAPHID_MAX_PAYLOAD_LEN ((HID_U2F_PACKET_LEN - 7U) + 128U * (HID_U2F_PACKET_LEN - 5U))
#define U2F_REG_RESP_HEADER_LEN 131U
#define U2F_REG_RESP_TRAILER    74U

/* --- Mock storage backed by an in-memory buffer for cert.der --- */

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

static struct Storage g_storage;
static const uint8_t* g_cert_data = NULL;
static size_t g_cert_size = 0;
static bool g_cert_exists = false;
static uint32_t g_notify_error_count = 0;

static void mock_set_cert(const uint8_t* data, size_t size) {
    g_cert_data = data;
    g_cert_size = size;
    g_cert_exists = (data != NULL);
}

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
        if(!g_cert_exists) return false;
        file->data = g_cert_data;
        file->size = g_cert_size;
        file->open = true;
        return true;
    }

    /* Other U2F files exist for u2f_data_check() */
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

/* --- Minimal FuriString, HAL, and FlipperFormat stubs for u2f_init/u2f_register --- */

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

void furi_hal_random_fill_buf(uint8_t* buf, uint32_t len) {
    for(uint32_t i = 0; i < len; i++) {
        buf[i] = (uint8_t)(0xA5U ^ (i * 13U + 1U));
    }
}

bool furi_hal_rtc_is_flag_set(FuriHalRtcFlag flag) {
    UNUSED(flag);
    return false;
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
    UNUSED(ff);
    UNUSED(key);
    UNUSED(data);
    UNUSED(data_size);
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
    if(data_size >= 1) data[0] = 0; /* U2F_CERT_STOCK */
    return true;
}

bool flipper_format_read_hex(FlipperFormat* ff, const char* key, uint8_t* data, uint32_t data_size) {
    memset(data, 0, data_size);
    if(strcmp(key, "Data") == 0) {
        if(strcmp(ff->path, U2F_CNT_FILE) == 0 && data_size >= 32) {
            /* U2fCounterData: counter=1, salt[24]=0, control=0xAA5500FF */
            uint32_t counter = 1;
            uint32_t control = 0xAA5500FFU;
            memcpy(data, &counter, 4);
            memcpy(data + 28, &control, 4);
        } else if(data_size >= 32) {
            /* Valid non-zero P-256 scalar / device key */
            data[31] = 0x07;
        }
    }
    return true;
}

static void u2f_test_evt_cb(U2fNotifyEvent evt, void* context) {
    UNUSED(context);
    if(evt == U2fNotifyError) {
        g_notify_error_count++;
    }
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

/* --- Tests --- */

static void test_stock_cert(const uint8_t* stock_cert, size_t stock_size) {
    mock_set_cert(stock_cert, stock_size);
    assert(u2f_data_cert_check() == true);

    uint8_t* payload = calloc(1, CTAPHID_MAX_PAYLOAD_LEN);
    assert(payload != NULL);
    uint32_t cert_len = u2f_data_cert_load(
        payload + U2F_REG_RESP_HEADER_LEN,
        CTAPHID_MAX_PAYLOAD_LEN - U2F_REG_RESP_HEADER_LEN - U2F_REG_RESP_TRAILER);
    assert(cert_len == stock_size);
    assert(memcmp(payload + U2F_REG_RESP_HEADER_LEN, stock_cert, stock_size) == 0);
    free(payload);

    /* Reject when caller max_len is smaller than the certificate */
    uint8_t* small_buf = calloc(1, stock_size - 1);
    assert(small_buf != NULL);
    assert(u2f_data_cert_load(small_buf, stock_size - 1) == 0);
    assert(u2f_data_cert_load(small_buf, 0) == 0);
    free(small_buf);
}

static void test_oversized_8196_cert_asan(void) {
    /* 8196-byte DER file: 0x30 0x82 0x20 0x00 + 8192 zero bytes */
    const size_t big_size = 8196;
    uint8_t* big_cert = calloc(1, big_size);
    assert(big_cert != NULL);
    big_cert[0] = 0x30;
    big_cert[1] = 0x82;
    big_cert[2] = 0x20;
    big_cert[3] = 0x00;

    mock_set_cert(big_cert, big_size);

    /* Must be rejected by startup check */
    assert(u2f_data_cert_check() == false);

    /* Must be rejected by runtime loader with zero ASan heap overflow */
    uint8_t* payload = calloc(1, CTAPHID_MAX_PAYLOAD_LEN);
    assert(payload != NULL);
    uint32_t cert_len = u2f_data_cert_load(
        payload + U2F_REG_RESP_HEADER_LEN,
        CTAPHID_MAX_PAYLOAD_LEN - U2F_REG_RESP_HEADER_LEN - U2F_REG_RESP_TRAILER);
    assert(cert_len == 0);

    free(payload);
    free(big_cert);
}

static void test_boundary_and_malformed_certs(void) {
    /* Exact U2F_CERT_MAX_LEN (2048 bytes): 30 82 07 FC + 2044 bytes */
    uint8_t* max_cert = calloc(1, U2F_CERT_MAX_LEN);
    assert(max_cert != NULL);
    size_t body_len = U2F_CERT_MAX_LEN - 4;
    max_cert[0] = 0x30;
    max_cert[1] = 0x82;
    max_cert[2] = (uint8_t)((body_len >> 8) & 0xFF);
    max_cert[3] = (uint8_t)(body_len & 0xFF);

    mock_set_cert(max_cert, U2F_CERT_MAX_LEN);
    assert(u2f_data_cert_check() == true);

    uint8_t* out = calloc(1, U2F_CERT_MAX_LEN);
    assert(out != NULL);
    assert(u2f_data_cert_load(out, U2F_CERT_MAX_LEN) == U2F_CERT_MAX_LEN);
    free(out);
    free(max_cert);

    /* One byte over U2F_CERT_MAX_LEN (2049 bytes): must fail both check and load */
    uint8_t* over_cert = calloc(1, U2F_CERT_MAX_LEN + 1);
    assert(over_cert != NULL);
    size_t over_body = U2F_CERT_MAX_LEN + 1 - 4;
    over_cert[0] = 0x30;
    over_cert[1] = 0x82;
    over_cert[2] = (uint8_t)((over_body >> 8) & 0xFF);
    over_cert[3] = (uint8_t)(over_body & 0xFF);

    mock_set_cert(over_cert, U2F_CERT_MAX_LEN + 1);
    assert(u2f_data_cert_check() == false);

    uint8_t* big_out = calloc(1, CTAPHID_MAX_PAYLOAD_LEN);
    assert(big_out != NULL);
    assert(u2f_data_cert_load(big_out, CTAPHID_MAX_PAYLOAD_LEN) == 0);
    free(big_out);
    free(over_cert);

    /* Valid 1-byte long-form DER length (0x81, length 0x80 -> 131 bytes total) */
    uint8_t cert_81[131];
    memset(cert_81, 0, sizeof(cert_81));
    cert_81[0] = 0x30;
    cert_81[1] = 0x81;
    cert_81[2] = 0x80;
    mock_set_cert(cert_81, sizeof(cert_81));
    assert(u2f_data_cert_check() == true);

    /* Non-canonical 0x81 (length < 0x80) must be rejected */
    uint8_t bad_81[10];
    memset(bad_81, 0, sizeof(bad_81));
    bad_81[0] = 0x30;
    bad_81[1] = 0x81;
    bad_81[2] = 0x07;
    mock_set_cert(bad_81, sizeof(bad_81));
    assert(u2f_data_cert_check() == false);

    /* Unsupported length-of-length 0x83 and indefinite 0x80 must be rejected */
    uint8_t bad_83[300];
    memset(bad_83, 0, sizeof(bad_83));
    bad_83[0] = 0x30;
    bad_83[1] = 0x83;
    bad_83[2] = 0x01;
    bad_83[3] = 0x28;
    mock_set_cert(bad_83, sizeof(bad_83));
    assert(u2f_data_cert_check() == false);

    bad_83[1] = 0x80;
    mock_set_cert(bad_83, sizeof(bad_83));
    assert(u2f_data_cert_check() == false);

    /* Wrong DER tag */
    uint8_t bad_tag[131];
    memcpy(bad_tag, cert_81, sizeof(bad_tag));
    bad_tag[0] = 0x31;
    mock_set_cert(bad_tag, sizeof(bad_tag));
    assert(u2f_data_cert_check() == false);

    /* Empty and tiny (< 4 byte) files */
    uint8_t tiny[3] = {0x30, 0x01, 0x00};
    mock_set_cert(tiny, 0);
    assert(u2f_data_cert_check() == false);
    uint8_t tiny_out[16];
    assert(u2f_data_cert_load(tiny_out, sizeof(tiny_out)) == 0);

    mock_set_cert(tiny, 3);
    assert(u2f_data_cert_check() == false);
}

static void test_u2f_register_and_toctou(const uint8_t* stock_cert, size_t stock_size) {
    mock_set_cert(stock_cert, stock_size);

    U2fData* u2f = u2f_alloc();
    assert(u2f != NULL);
    memset(u2f, 0, 1); /* allocated by furi/malloc */
    u2f_set_event_callback(u2f, u2f_test_evt_cb, NULL);
    assert(u2f_init(u2f) == true);

    /* 1. Normal U2F_CMD_REGISTER with stock cert succeeds */
    uint8_t* payload = calloc(1, CTAPHID_MAX_PAYLOAD_LEN);
    assert(payload != NULL);
    payload[0] = 0x00; /* CLA */
    payload[1] = 0x01; /* U2F_CMD_REGISTER */
    payload[2] = 0x03;
    payload[3] = 0x00;
    payload[6] = 64; /* Lc = 64 (32 challenge + 32 app_id) */
    memset(payload + 7, 0x42, 64);

    u2f_confirm_user_present(u2f);
    uint16_t resp_len = u2f_msg_parse(u2f, payload, 71);
    assert(resp_len > U2F_REG_RESP_HEADER_LEN + stock_size + 2);
    assert(resp_len <= CTAPHID_MAX_PAYLOAD_LEN);
    assert(payload[0] == 0x05);
    assert(memcmp(payload + U2F_REG_RESP_HEADER_LEN, stock_cert, stock_size) == 0);
    assert(payload[resp_len - 2] == 0x90 && payload[resp_len - 1] == 0x00);

    /* 2. TOCTOU: swap cert.der to 8196-byte oversized file after u2f_init */
    const size_t big_size = 8196;
    uint8_t* big_cert = calloc(1, big_size);
    assert(big_cert != NULL);
    big_cert[0] = 0x30;
    big_cert[1] = 0x82;
    big_cert[2] = 0x20;
    big_cert[3] = 0x00;
    mock_set_cert(big_cert, big_size);

    memset(payload, 0, CTAPHID_MAX_PAYLOAD_LEN);
    payload[0] = 0x00;
    payload[1] = 0x01; /* U2F_CMD_REGISTER */
    payload[2] = 0x03;
    payload[3] = 0x00;
    payload[6] = 64;
    memset(payload + 7, 0x43, 64);

    g_notify_error_count = 0;
    u2f_confirm_user_present(u2f);
    uint16_t err_len = u2f_msg_parse(u2f, payload, 71);
    assert(err_len == 2);
    assert(payload[0] == 0x6D && payload[1] == 0x00); /* state_not_supported */
    assert(g_notify_error_count == 1);

    free(big_cert);
    free(payload);
    u2f_free(u2f);
}

int main(int argc, char** argv) {
    assert(argc == 2);
    size_t stock_size = 0;
    uint8_t* stock_cert = load_file_from_disk(argv[1], &stock_size);

    test_stock_cert(stock_cert, stock_size);
    test_oversized_8196_cert_asan();
    test_boundary_and_malformed_certs();
    test_u2f_register_and_toctou(stock_cert, stock_size);

    free(stock_cert);
    printf("u2f_cert host tests: ALL PASSED\n");
    return 0;
}
