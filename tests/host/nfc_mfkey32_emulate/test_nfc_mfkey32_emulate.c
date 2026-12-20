#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <furi.h>
#include <stream/buffered_file_stream.h>
#include "applications/main/nfc/helpers/mfkey32_logger.h"

// ---- Stubs for storage / buffered_file_stream / mf_classic ----

struct Storage {
    int dummy;
};

struct Stream {
    FILE* fp;
};

static struct Storage fake_storage;
static int storage_open_count = 0;
static int stream_open_attempts = 0;
static bool fail_storage_open = false;

void* furi_record_open(const char* name) {
    assert(strcmp(name, RECORD_STORAGE) == 0);
    storage_open_count++;
    return &fake_storage;
}

void furi_record_close(const char* name) {
    assert(strcmp(name, RECORD_STORAGE) == 0);
    assert(storage_open_count > 0);
    storage_open_count--;
}

Stream* buffered_file_stream_alloc(Storage* storage) {
    assert(storage == &fake_storage);
    Stream* stream = calloc(1, sizeof(Stream));
    assert(stream != NULL);
    return stream;
}

bool buffered_file_stream_open(
    Stream* stream,
    const char* path,
    FS_AccessMode access_mode,
    FS_OpenMode open_mode) {
    assert(stream != NULL);
    assert(path != NULL);
    assert(access_mode == FSAM_WRITE);
    assert(open_mode == FSOM_OPEN_APPEND);

    stream_open_attempts++;
    if(fail_storage_open) {
        return false;
    }

    stream->fp = fopen(path, "a");
    return stream->fp != NULL;
}

bool buffered_file_stream_close(Stream* stream) {
    assert(stream != NULL);
    if(stream->fp) {
        fclose(stream->fp);
        stream->fp = NULL;
    }
    return true;
}

bool stream_write_string(Stream* stream, FuriString* string) {
    assert(stream != NULL);
    assert(stream->fp != NULL);
    const char* cstr = furi_string_get_cstr(string);
    size_t len = strlen(cstr);
    return fwrite(cstr, 1, len, stream->fp) == len;
}

void stream_free(Stream* stream) {
    assert(stream != NULL);
    assert(stream->fp == NULL);
    free(stream);
}

uint8_t mf_classic_get_sector_by_block(uint8_t block_num) {
    if(block_num < 128) {
        return block_num / 4;
    }
    return 32 + (block_num - 128) / 16;
}

// ---- Helpers ----

static MfClassicAuthContext
    make_auth(uint8_t block_num, MfClassicKeyType key_type, uint32_t nt, uint32_t nr, uint32_t ar) {
    MfClassicAuthContext ctx = {
        .block_num = block_num,
        .key_type = key_type,
        .nt = {.data = {(nt >> 24) & 0xFF, (nt >> 16) & 0xFF, (nt >> 8) & 0xFF, nt & 0xFF}},
        .nr = {.data = {(nr >> 24) & 0xFF, (nr >> 16) & 0xFF, (nr >> 8) & 0xFF, nr & 0xFF}},
        .ar = {.data = {(ar >> 24) & 0xFF, (ar >> 16) & 0xFF, (ar >> 8) & 0xFF, ar & 0xFF}},
    };
    return ctx;
}

// Mirrors nfc_protocol_support_scene_emulate_on_exit logger teardown logic.
static void simulate_emulate_on_exit(Mfkey32Logger** logger_slot, const char* log_path) {
    if(*logger_slot) {
        if(mfkey32_logger_get_params_num(*logger_slot) > 0) {
            mfkey32_logger_save_params(*logger_slot, log_path);
        }
        mfkey32_logger_free(*logger_slot);
        *logger_slot = NULL;
    }
}

static char* read_file_all(const char* path) {
    FILE* fp = fopen(path, "r");
    assert(fp != NULL);
    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    assert(sz >= 0);
    rewind(fp);
    char* buf = malloc((size_t)sz + 1);
    assert(buf != NULL);
    size_t n = fread(buf, 1, (size_t)sz, fp);
    buf[n] = '\0';
    fclose(fp);
    return buf;
}

// ---- Tests ----

static void test_alloc_zero_initializes_counters(void) {
    // Poison a heap block of similar size and free it to catch uninitialized fields on host malloc.
    void* dirty = malloc(256);
    assert(dirty != NULL);
    memset(dirty, 0xA5, 256);
    free(dirty);

    Mfkey32Logger* logger = mfkey32_logger_alloc(0x11223344);
    assert(mfkey32_logger_get_params_num(logger) == 0);

    // Ensure nonces_saves starts at 0 by adding a valid pair and confirming it is accepted.
    MfClassicAuthContext a0 = make_auth(4, MfClassicKeyTypeA, 0x01020304, 0x11121314, 0x21222324);
    MfClassicAuthContext a1 = make_auth(4, MfClassicKeyTypeA, 0x05060708, 0x15161718, 0x25262728);
    mfkey32_logger_add_nonce(logger, &a0);
    assert(mfkey32_logger_get_params_num(logger) == 0);
    mfkey32_logger_add_nonce(logger, &a1);
    assert(mfkey32_logger_get_params_num(logger) == 1);

    mfkey32_logger_free(logger);
}

static void test_exit_with_zero_nonces_does_not_write(const char* log_path) {
    remove(log_path);
    stream_open_attempts = 0;

    Mfkey32Logger* logger = mfkey32_logger_alloc(0xDEADBEEF);
    // Single auth attempt does not complete a pair.
    MfClassicAuthContext a0 = make_auth(0, MfClassicKeyTypeA, 0xAAAAAAAA, 0xBBBBBBBB, 0xCCCCCCCC);
    mfkey32_logger_add_nonce(logger, &a0);
    assert(mfkey32_logger_get_params_num(logger) == 0);

    simulate_emulate_on_exit(&logger, log_path);
    assert(logger == NULL);
    assert(stream_open_attempts == 0);
    assert(storage_open_count == 0);
    assert(fopen(log_path, "r") == NULL);
}

static void test_emulate_collects_and_appends_pairs(const char* log_path) {
    remove(log_path);
    stream_open_attempts = 0;
    fail_storage_open = false;

    // Session 1: 2 auths for sector 1 Key A, 2 auths for sector 2 Key B, 1 orphan auth for sector 3 Key A.
    Mfkey32Logger* logger = mfkey32_logger_alloc(0x12345678);
    MfClassicAuthContext s1a_0 =
        make_auth(4, MfClassicKeyTypeA, 0x10000001, 0x20000001, 0x30000001);
    MfClassicAuthContext s2b_0 =
        make_auth(8, MfClassicKeyTypeB, 0x40000001, 0x50000001, 0x60000001);
    MfClassicAuthContext s1a_1 =
        make_auth(5, MfClassicKeyTypeA, 0x10000002, 0x20000002, 0x30000002);
    MfClassicAuthContext s3a_0 =
        make_auth(12, MfClassicKeyTypeA, 0x70000001, 0x80000001, 0x90000001);
    MfClassicAuthContext s2b_1 =
        make_auth(11, MfClassicKeyTypeB, 0x40000002, 0x50000002, 0x60000002);

    mfkey32_logger_add_nonce(logger, &s1a_0);
    mfkey32_logger_add_nonce(logger, &s2b_0);
    mfkey32_logger_add_nonce(logger, &s1a_1);
    mfkey32_logger_add_nonce(logger, &s3a_0);
    mfkey32_logger_add_nonce(logger, &s2b_1);
    assert(mfkey32_logger_get_params_num(logger) == 2);

    simulate_emulate_on_exit(&logger, log_path);
    assert(logger == NULL);
    assert(stream_open_attempts == 1);
    assert(storage_open_count == 0);

    // Session 2: append another pair from a second card/session.
    logger = mfkey32_logger_alloc(0xAABBCCDD);
    MfClassicAuthContext s0b_0 =
        make_auth(0, MfClassicKeyTypeB, 0x01010101, 0x02020202, 0x03030303);
    MfClassicAuthContext s0b_1 =
        make_auth(1, MfClassicKeyTypeB, 0x04040404, 0x05050505, 0x06060606);
    mfkey32_logger_add_nonce(logger, &s0b_0);
    mfkey32_logger_add_nonce(logger, &s0b_1);
    assert(mfkey32_logger_get_params_num(logger) == 1);

    simulate_emulate_on_exit(&logger, log_path);
    assert(logger == NULL);
    assert(stream_open_attempts == 2);
    assert(storage_open_count == 0);

    char* content = read_file_all(log_path);
    const char* expected =
        "Sec 1 key A cuid 12345678 nt0 10000001 nr0 20000001 ar0 30000001 nt1 10000002 nr1 20000002 ar1 30000002\n"
        "Sec 2 key B cuid 12345678 nt0 40000001 nr0 50000001 ar0 60000001 nt1 40000002 nr1 50000002 ar1 60000002\n"
        "Sec 0 key B cuid aabbccdd nt0 01010101 nr0 02020202 ar0 03030303 nt1 04040404 nr1 05050505 ar1 06060606\n";
    assert(strcmp(content, expected) == 0);
    free(content);
    remove(log_path);
}

static void test_exit_without_sd_card_does_not_crash_or_leak(const char* log_path) {
    stream_open_attempts = 0;
    fail_storage_open = true;

    Mfkey32Logger* logger = mfkey32_logger_alloc(0xCAFEBABE);
    MfClassicAuthContext a0 = make_auth(0, MfClassicKeyTypeA, 0x11111111, 0x22222222, 0x33333333);
    MfClassicAuthContext a1 = make_auth(0, MfClassicKeyTypeA, 0x44444444, 0x55555555, 0x66666666);
    mfkey32_logger_add_nonce(logger, &a0);
    mfkey32_logger_add_nonce(logger, &a1);

    simulate_emulate_on_exit(&logger, log_path);
    assert(logger == NULL);
    assert(stream_open_attempts == 1);
    assert(storage_open_count == 0);

    fail_storage_open = false;
}

static void test_non_mf_classic_null_logger_exit(const char* log_path) {
    stream_open_attempts = 0;
    Mfkey32Logger* logger = NULL;
    simulate_emulate_on_exit(&logger, log_path);
    assert(logger == NULL);
    assert(stream_open_attempts == 0);
}

int main(void) {
    const char* log_path = "/tmp/test_mfkey32_emulate.log";
    test_alloc_zero_initializes_counters();
    test_exit_with_zero_nonces_does_not_write(log_path);
    test_emulate_collects_and_appends_pairs(log_path);
    test_exit_without_sd_card_does_not_crash_or_leak(log_path);
    test_non_mf_classic_null_logger_exit(log_path);
    puts("nfc_mfkey32_emulate: all tests passed");
    return 0;
}
