#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <furi.h>
#include <furi_hal_cortex.h>
#include <furi_hal_rtc.h>
#include <storage/storage.h>
#include <lib/nfc/nfc.h>
#include <applications/main/nfc/helpers/nfc_trace.h>
#include <applications/main/nfc/helpers/nfc_trace_export.h>

/* --- Minimal Storage & RTC mocks --- */

struct Storage {
    char last_mkdir[256];
    char last_path[256];
    uint8_t written[16384];
    size_t written_len;
    size_t open_count;
    size_t write_count;
    size_t fail_on_write;
    size_t fail_short_len;
};

struct File {
    Storage* storage;
    bool open;
};

bool storage_simply_mkdir(Storage* storage, const char* path) {
    snprintf(storage->last_mkdir, sizeof(storage->last_mkdir), "%s", path);
    return true;
}

File* storage_file_alloc(Storage* storage) {
    File* f = calloc(1, sizeof(File));
    f->storage = storage;
    return f;
}

void storage_file_free(File* file) {
    free(file);
}

bool storage_file_open(
    File* file,
    const char* path,
    FS_AccessMode access_mode,
    FS_OpenMode open_mode) {
    (void)access_mode;
    (void)open_mode;
    snprintf(file->storage->last_path, sizeof(file->storage->last_path), "%s", path);
    file->storage->written_len = 0;
    file->storage->write_count = 0;
    file->storage->open_count++;
    file->open = true;
    return true;
}

size_t storage_file_write(File* file, const void* buff, size_t bytes_to_write) {
    assert(file->open);
    file->storage->write_count++;
    if(file->storage->fail_on_write > 0 &&
       file->storage->write_count == file->storage->fail_on_write) {
        size_t partial = file->storage->fail_short_len;
        if(partial >= bytes_to_write) {
            partial = bytes_to_write > 0 ? bytes_to_write - 1U : 0U;
        }
        if(partial > 0) {
            assert(file->storage->written_len + partial <= sizeof(file->storage->written));
            memcpy(file->storage->written + file->storage->written_len, buff, partial);
            file->storage->written_len += partial;
        }
        return partial;
    }
    assert(file->storage->written_len + bytes_to_write <= sizeof(file->storage->written));
    memcpy(file->storage->written + file->storage->written_len, buff, bytes_to_write);
    file->storage->written_len += bytes_to_write;
    return bytes_to_write;
}

bool storage_file_close(File* file) {
    file->open = false;
    return true;
}

void furi_hal_rtc_get_datetime(DateTime* datetime) {
    datetime->year = 2026;
    datetime->month = 12;
    datetime->day = 22;
    datetime->hour = 14;
    datetime->minute = 30;
    datetime->second = 45;
}

/* --- Minimal Cortex DWT CYCCNT mock --- */

static uint32_t mock_cyccnt = 0;

FuriHalCortexTimer furi_hal_cortex_timer_get(uint32_t timeout_us) {
    (void)timeout_us;
    FuriHalCortexTimer timer = {.start = mock_cyccnt, .value = 0};
    return timer;
}

uint32_t furi_hal_cortex_instructions_per_microsecond(void) {
    return 64U;
}

/* --- Independent Proxmark3 .trace parser --- */

typedef struct {
    uint32_t timestamp;
    uint16_t duration;
    uint16_t data_len;
    bool is_response;
    uint8_t frame[NFC_TRACE_MAX_FRAME_BYTES];
    uint8_t parity[(NFC_TRACE_MAX_FRAME_BYTES + 7U) / 8U];
    size_t parity_len;
} Pm3ParsedRecord;

static size_t
    pm3_parse_trace(const uint8_t* buf, size_t len, Pm3ParsedRecord* out, size_t max_records) {
    size_t pos = 0;
    size_t count = 0;

    while(pos < len) {
        assert(pos + 8 <= len);
        uint32_t ts = (uint32_t)buf[pos] | ((uint32_t)buf[pos + 1] << 8) |
                      ((uint32_t)buf[pos + 2] << 16) | ((uint32_t)buf[pos + 3] << 24);
        uint16_t dur = (uint16_t)((uint16_t)buf[pos + 4] | ((uint16_t)buf[pos + 5] << 8));
        uint16_t lf = (uint16_t)((uint16_t)buf[pos + 6] | ((uint16_t)buf[pos + 7] << 8));
        pos += 8;

        uint16_t dlen = lf & 0x7FFFU;
        bool is_resp = (lf & 0x8000U) != 0;
        assert(dlen > 0 && dlen <= NFC_TRACE_MAX_FRAME_BYTES);
        size_t plen = (dlen - 1U) / 8U + 1U;
        assert(pos + dlen + plen <= len);

        assert(count < max_records);
        Pm3ParsedRecord* r = &out[count++];
        r->timestamp = ts;
        r->duration = dur;
        r->data_len = dlen;
        r->is_response = is_resp;
        r->parity_len = plen;
        memcpy(r->frame, buf + pos, dlen);
        pos += dlen;
        memcpy(r->parity, buf + pos, plen);
        pos += plen;
    }

    assert(pos == len);
    return count;
}

static uint8_t pm3_get_parity_bit(const Pm3ParsedRecord* r, size_t idx) {
    return (uint8_t)((r->parity[idx >> 3] >> (7U - (idx & 7U))) & 1U);
}

static uint8_t expected_odd_parity(uint8_t b) {
    return (uint8_t)((__builtin_parity(b) ^ 1U) & 1U);
}

/* --- Tests --- */

static void test_pm3_export_unanswered_and_parity(void) {
    NfcTrace* trace = nfc_trace_alloc();
    assert(trace != NULL);
    assert(nfc_trace_count(trace) == 0);

    // 1. Unanswered 7-bit magic probe 40(7) from reader
    const uint8_t magic40[] = {0x40};
    nfc_trace_append(trace, 0, false, magic40, NULL, 7);

    // 2. Active reader HALT frame 50 00 57 CD
    const uint8_t halt[] = {0x50, 0x00, 0x57, 0xCD};
    nfc_trace_append(trace, 1200, false, halt, NULL, 32);

    // 3. Unanswered 7-bit REQA 26(7) sent to halted card
    const uint8_t reqa[] = {0x26};
    nfc_trace_append(trace, 2500, false, reqa, NULL, 7);

    // 4. Tag response ATQA 04 00 (standard odd parity)
    const uint8_t atqa[] = {0x04, 0x00};
    nfc_trace_append(trace, 3800, true, atqa, NULL, 16);

    // 5. Crypto1 encrypted 9-byte reader frame with custom parity bits (LSB-first in BitBuffer)
    const uint8_t enc_rx[9] = {0xAA, 0x55, 0x12, 0x34, 0x56, 0x78, 0x9A, 0xBC, 0xDE};
    // Custom parity bits: b0=1, b1=0, b2=1, b3=1, b4=0, b5=0, b6=1, b7=0 -> byte0 = 0b01001101 = 0x4D
    // b8=1 -> byte1 = 0x01
    const uint8_t enc_rx_par[2] = {0x4D, 0x01};
    nfc_trace_append(trace, 5000, false, enc_rx, enc_rx_par, 72);

    // 6. Crypto1 encrypted 4-byte tag response with custom parity bits
    const uint8_t enc_tx[4] = {0xDE, 0xAD, 0xBE, 0xEF};
    // Custom parity bits: b0=0, b1=1, b2=0, b3=1 -> 0b00001010 = 0x0A
    const uint8_t enc_tx_par[1] = {0x0A};
    nfc_trace_append(trace, 6200, true, enc_tx, enc_tx_par, 32);

    assert(nfc_trace_count(trace) == 6);

    Storage storage = {0};
    bool saved = nfc_trace_export_save(trace, &storage, "AccessCard");
    assert(saved);
    assert(strcmp(storage.last_mkdir, "/ext/nfc/traces") == 0);
    assert(strcmp(storage.last_path, "/ext/nfc/traces/AccessCard_20261222_143045.trace") == 0);
    assert(nfc_trace_count(trace) == 0); // Cleared after read

    Pm3ParsedRecord recs[16];
    size_t n = pm3_parse_trace(storage.written, storage.written_len, recs, 16);
    assert(n == 6);

    // Verify 40(7)
    assert(recs[0].timestamp == 0);
    assert(recs[0].duration == 7 * 128);
    assert(!recs[0].is_response);
    assert(recs[0].data_len == 1);
    assert(recs[0].frame[0] == 0x40);
    assert(pm3_get_parity_bit(&recs[0], 0) == expected_odd_parity(0x40));

    // Verify HALT
    assert(recs[1].timestamp == 1200);
    assert(!recs[1].is_response);
    assert(recs[1].data_len == 4);
    assert(memcmp(recs[1].frame, halt, 4) == 0);
    for(size_t i = 0; i < 4; i++) {
        assert(pm3_get_parity_bit(&recs[1], i) == expected_odd_parity(halt[i]));
    }

    // Verify REQA 26(7)
    assert(recs[2].timestamp == 2500);
    assert(!recs[2].is_response);
    assert(recs[2].data_len == 1);
    assert(recs[2].frame[0] == 0x26);

    // Verify tag ATQA
    assert(recs[3].timestamp == 3800);
    assert(recs[3].is_response);
    assert(recs[3].data_len == 2);
    assert(memcmp(recs[3].frame, atqa, 2) == 0);

    // Verify Crypto1 RX custom parity (converted from LSB-first 0x4D, 0x01 to PM3 MSB-first)
    assert(recs[4].timestamp == 5000);
    assert(!recs[4].is_response);
    assert(recs[4].data_len == 9);
    assert(recs[4].parity_len == 2);
    assert(memcmp(recs[4].frame, enc_rx, 9) == 0);
    const uint8_t expected_rx_pbits[9] = {1, 0, 1, 1, 0, 0, 1, 0, 1};
    for(size_t i = 0; i < 9; i++) {
        assert(pm3_get_parity_bit(&recs[4], i) == expected_rx_pbits[i]);
    }

    // Verify Crypto1 TX custom parity (0x0A LSB-first -> b0=0, b1=1, b2=0, b3=1)
    assert(recs[5].timestamp == 6200);
    assert(recs[5].is_response);
    assert(recs[5].data_len == 4);
    assert(memcmp(recs[5].frame, enc_tx, 4) == 0);
    const uint8_t expected_tx_pbits[4] = {0, 1, 0, 1};
    for(size_t i = 0; i < 4; i++) {
        assert(pm3_get_parity_bit(&recs[5], i) == expected_tx_pbits[i]);
    }

    // Empty trace should not open/write a file
    assert(!nfc_trace_export_save(trace, &storage, "AccessCard"));
    assert(storage.open_count == 1);

    // Unsaved card uses default nfc_ prefix
    nfc_trace_append(trace, 100, false, magic40, NULL, 7);
    assert(nfc_trace_export_save(trace, &storage, ""));
    assert(strcmp(storage.last_path, "/ext/nfc/traces/nfc_20261222_143045.trace") == 0);

    nfc_trace_free(trace);
}

static void test_capture_callback_cyccnt(void) {
    NfcTrace* trace = nfc_trace_alloc();
    assert(trace != NULL);

    const uint8_t reqa[] = {0x26};
    const uint8_t atqa[] = {0x04, 0x00};

    // Start near uint32_t wrap-around to verify unsigned delta handling
    mock_cyccnt = 0xFFFFFF00U;
    nfc_trace_capture_callback(false, 7, reqa, NULL, trace);
    // Advance by 6400 CPU cycles (= 100 us at 64 MHz => 1356 carrier cycles)
    mock_cyccnt += 6400U;
    nfc_trace_capture_callback(true, 16, atqa, NULL, trace);

    Storage storage = {0};
    assert(nfc_trace_export_save(trace, &storage, "Wrap"));

    Pm3ParsedRecord recs[4];
    size_t n = pm3_parse_trace(storage.written, storage.written_len, recs, 4);
    assert(n == 2);
    assert(recs[0].timestamp == 0);
    assert(!recs[0].is_response);
    assert(recs[1].timestamp == 1356);
    assert(recs[1].is_response);

    nfc_trace_free(trace);
}

typedef struct {
    uint32_t first_ts;
    uint32_t last_ts;
    size_t count;
} WrapCheckCtx;

static bool wrap_check_cb(
    uint32_t timestamp_fc,
    bool is_response,
    size_t bits,
    const uint8_t* data,
    const uint8_t* parity,
    void* context) {
    (void)parity;
    WrapCheckCtx* ctx = context;
    assert(bits == 128);
    assert(is_response == ((timestamp_fc & 1U) != 0));
    assert(data[0] == (uint8_t)(timestamp_fc & 0xFFU));
    assert(data[15] == (uint8_t)((timestamp_fc >> 8) & 0xFFU));
    if(ctx->count == 0) {
        ctx->first_ts = timestamp_fc;
    } else {
        assert(timestamp_fc == ctx->last_ts + 1U);
    }
    ctx->last_ts = timestamp_fc;
    ctx->count++;
    return true;
}

static void test_ring_buffer_wrap_eviction(void) {
    NfcTrace* trace = nfc_trace_alloc();
    assert(trace != NULL);

    // Each record = 8 (header) + 16 (data) + 2 (parity) = 26 bytes.
    // 8192 / 26 = 315 records max. Push 1000 records to wrap multiple times.
    uint8_t frame[16];
    uint8_t parity[2] = {0xAA, 0x55};
    for(uint32_t i = 0; i < 1000; i++) {
        memset(frame, (int)(i & 0xFFU), sizeof(frame));
        frame[15] = (uint8_t)((i >> 8) & 0xFFU);
        nfc_trace_append(trace, i, (i & 1U) != 0, frame, parity, 128);
    }

    size_t expected_fit = NFC_TRACE_BUFFER_SIZE / 26U;
    assert(nfc_trace_count(trace) == expected_fit);

    WrapCheckCtx ctx = {0};
    size_t visited = nfc_trace_read_entries(trace, wrap_check_cb, &ctx);
    assert(visited == expected_fit);
    assert(ctx.count == expected_fit);
    assert(ctx.last_ts == 999U);
    assert(ctx.first_ts == 1000U - (uint32_t)expected_fit);
    assert(nfc_trace_count(trace) == 0);

    nfc_trace_free(trace);
}

static void test_max_frame_258_and_259_reject(void) {
    NfcTrace* trace = nfc_trace_alloc();
    assert(trace != NULL);

    uint8_t frame258[258];
    uint8_t parity258[33];
    for(size_t i = 0; i < sizeof(frame258); i++) {
        frame258[i] = (uint8_t)(i ^ 0x5AU);
    }
    memset(parity258, 0xA5, sizeof(parity258));

    /* 258-byte frame without parity (standard ISO14443-A 256B + 2B CRC) is accepted */
    nfc_trace_append(trace, 1000, true, frame258, NULL, sizeof(frame258) * 8U);
    assert(nfc_trace_count(trace) == 1);

    /* 258-byte frame with custom parity is accepted */
    nfc_trace_append(trace, 2000, false, frame258, parity258, sizeof(frame258) * 8U);
    assert(nfc_trace_count(trace) == 2);

    /* 259-byte frame exceeds NFC_TRACE_MAX_FRAME_BYTES and is rejected */
    uint8_t frame259[259];
    memset(frame259, 0xCC, sizeof(frame259));
    nfc_trace_append(trace, 3000, true, frame259, NULL, sizeof(frame259) * 8U);
    assert(nfc_trace_count(trace) == 2);

    /* Export also rejects 259-byte frames and encodes 258-byte frames */
    uint8_t enc_buf[320];
    assert(
        nfc_trace_export_encode_record(
            3000, true, sizeof(frame259) * 8U, frame259, NULL, enc_buf, sizeof(enc_buf)) == 0);

    Storage storage = {0};
    assert(nfc_trace_export_save(trace, &storage, "Max258"));
    Pm3ParsedRecord recs[4];
    size_t n = pm3_parse_trace(storage.written, storage.written_len, recs, 4);
    assert(n == 2);
    assert(recs[0].data_len == 258);
    assert(recs[0].is_response);
    assert(recs[0].parity_len == 33);
    assert(memcmp(recs[0].frame, frame258, 258) == 0);
    assert(recs[1].data_len == 258);
    assert(!recs[1].is_response);
    assert(recs[1].parity_len == 33);
    assert(memcmp(recs[1].frame, frame258, 258) == 0);

    nfc_trace_free(trace);
}

static void test_buffered_full_trace_write_count(void) {
    NfcTrace* trace = nfc_trace_alloc();
    assert(trace != NULL);

    // Each 4-byte frame without parity uses 8 (header) + 4 (data) = 12 bytes in NfcTrace.
    // 8192 / 12 = 682 records fill the 8192-byte ring buffer.
    // Each encoded PM3 record is 8 (header) + 4 (data) + 1 (parity) = 13 bytes -> 8866 bytes total.
    const size_t expected_fit = NFC_TRACE_BUFFER_SIZE / 12U;
    uint8_t frame[4];
    for(size_t i = 0; i < expected_fit; i++) {
        frame[0] = (uint8_t)(i & 0xFFU);
        frame[1] = (uint8_t)((i >> 8) & 0xFFU);
        frame[2] = (uint8_t)((i * 3U) & 0xFFU);
        frame[3] = (uint8_t)(~i & 0xFFU);
        nfc_trace_append(trace, (uint32_t)(i * 100U), (i & 1U) != 0, frame, NULL, 32);
    }
    assert(nfc_trace_count(trace) == expected_fit);

    Storage storage = {0};
    assert(nfc_trace_export_save(trace, &storage, "FullTrace"));
    assert(storage.written_len == expected_fit * 13U);
    assert(storage.write_count <= 20U);
    assert(storage.write_count == (storage.written_len + 511U) / 512U);

    Pm3ParsedRecord* recs = calloc(expected_fit, sizeof(Pm3ParsedRecord));
    assert(recs != NULL);
    size_t n = pm3_parse_trace(storage.written, storage.written_len, recs, expected_fit);
    assert(n == expected_fit);

    for(size_t i = 0; i < expected_fit; i++) {
        assert(recs[i].timestamp == (uint32_t)(i * 100U));
        assert(recs[i].duration == 32U * 128U);
        assert(recs[i].is_response == ((i & 1U) != 0));
        assert(recs[i].data_len == 4U);
        assert(recs[i].frame[0] == (uint8_t)(i & 0xFFU));
        assert(recs[i].frame[1] == (uint8_t)((i >> 8) & 0xFFU));
        assert(recs[i].frame[2] == (uint8_t)((i * 3U) & 0xFFU));
        assert(recs[i].frame[3] == (uint8_t)(~i & 0xFFU));
        for(size_t b = 0; b < 4U; b++) {
            assert(pm3_get_parity_bit(&recs[i], b) == expected_odd_parity(recs[i].frame[b]));
        }
    }

    free(recs);
    nfc_trace_free(trace);
}

static void test_buffered_exact_chunk_boundary(void) {
    NfcTrace* trace = nfc_trace_alloc();
    assert(trace != NULL);

    // Each 7-byte frame encodes to 8 (header) + 7 (data) + 1 (parity) = 16 bytes.
    // 32 records = 512 bytes exact, so export should flush once with no trailing write.
    uint8_t frame[7];
    for(size_t i = 0; i < 32U; i++) {
        memset(frame, (int)(i + 1U), sizeof(frame));
        nfc_trace_append(trace, (uint32_t)(i * 50U), (i & 1U) != 0, frame, NULL, 56);
    }

    Storage storage = {0};
    assert(nfc_trace_export_save(trace, &storage, "Exact512"));
    assert(storage.written_len == 512U);
    assert(storage.write_count == 1U);

    Pm3ParsedRecord recs[32];
    size_t n = pm3_parse_trace(storage.written, storage.written_len, recs, 32U);
    assert(n == 32U);
    for(size_t i = 0; i < 32U; i++) {
        assert(recs[i].timestamp == (uint32_t)(i * 50U));
        assert(recs[i].data_len == 7U);
        assert(recs[i].frame[0] == (uint8_t)(i + 1U));
    }

    nfc_trace_free(trace);
}

static void test_buffered_write_failures(void) {
    NfcTrace* trace = nfc_trace_alloc();
    assert(trace != NULL);

    const uint8_t frame[4] = {0x50, 0x00, 0x57, 0xCD};

    // 1. Mid-stream flush failure: 100 records * 13 bytes = 1300 bytes (would be 3 writes).
    // Fail on the 2nd 512-byte flush and verify export stops immediately and returns false.
    for(uint32_t i = 0; i < 100U; i++) {
        nfc_trace_append(trace, i * 10U, false, frame, NULL, 32);
    }
    Storage storage = {
        .fail_on_write = 2,
        .fail_short_len = 100,
    };
    assert(!nfc_trace_export_save(trace, &storage, "MidFail"));
    assert(storage.write_count == 2U);
    assert(nfc_trace_count(trace) == 0);

    // 2. Final flush failure (single partial chunk): 5 records * 13 bytes = 65 bytes.
    for(uint32_t i = 0; i < 5U; i++) {
        nfc_trace_append(trace, i * 10U, true, frame, NULL, 32);
    }
    Storage tail_only_storage = {
        .fail_on_write = 1,
        .fail_short_len = 10,
    };
    assert(!nfc_trace_export_save(trace, &tail_only_storage, "TailOnlyFail"));
    assert(tail_only_storage.write_count == 1U);

    // 3. Final flush failure after a successful full chunk: 50 records * 13 bytes = 650 bytes.
    for(uint32_t i = 0; i < 50U; i++) {
        nfc_trace_append(trace, i * 10U, false, frame, NULL, 32);
    }
    Storage final_chunk_storage = {
        .fail_on_write = 2,
        .fail_short_len = 0,
    };
    assert(!nfc_trace_export_save(trace, &final_chunk_storage, "FinalFail"));
    assert(final_chunk_storage.write_count == 2U);

    nfc_trace_free(trace);
}

int main(void) {
    test_pm3_export_unanswered_and_parity();
    test_capture_callback_cyccnt();
    test_ring_buffer_wrap_eviction();
    test_max_frame_258_and_259_reject();
    test_buffered_full_trace_write_count();
    test_buffered_exact_chunk_boundary();
    test_buffered_write_failures();
    printf("nfc_emu_trace: all tests passed\n");
    return 0;
}
