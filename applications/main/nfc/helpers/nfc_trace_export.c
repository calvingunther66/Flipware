#include "nfc_trace_export.h"

#include <furi.h>
#include <furi_hal_rtc.h>
#include <datetime/datetime.h>
#include <string.h>

#define TAG "NfcTraceExport"

#define PM3_TRACE_HDR_LEN        (8U)
#define PM3_TRACE_MAX_DATA_LEN   (NFC_TRACE_MAX_FRAME_BYTES)
#define PM3_TRACE_MAX_PARITY_LEN ((PM3_TRACE_MAX_DATA_LEN + 7U) / 8U)
#define PM3_TRACE_MAX_RECORD_LEN \
    (PM3_TRACE_HDR_LEN + PM3_TRACE_MAX_DATA_LEN + PM3_TRACE_MAX_PARITY_LEN)

static inline uint8_t nfc_trace_odd_parity8(uint8_t byte) {
    return (uint8_t)((__builtin_parity(byte) ^ 1U) & 1U);
}

size_t nfc_trace_export_encode_record(
    uint32_t timestamp_fc,
    bool is_response,
    size_t bits,
    const uint8_t* data,
    const uint8_t* parity,
    uint8_t* out_buf,
    size_t out_cap) {
    if(!data || !out_buf || bits == 0) return 0;

    size_t data_len = (bits + 7U) / 8U;
    if(data_len == 0 || data_len > PM3_TRACE_MAX_DATA_LEN) return 0;

    size_t parity_len = (data_len + 7U) / 8U;
    size_t total_len = PM3_TRACE_HDR_LEN + data_len + parity_len;
    if(total_len > out_cap) return 0;

    uint32_t dur_calc = (uint32_t)bits * 128U;
    uint16_t duration = (dur_calc > UINT16_MAX) ? UINT16_MAX : (uint16_t)dur_calc;
    uint16_t len_flag = (uint16_t)((data_len & 0x7FFFU) | (is_response ? 0x8000U : 0U));

    out_buf[0] = (uint8_t)(timestamp_fc & 0xFFU);
    out_buf[1] = (uint8_t)((timestamp_fc >> 8) & 0xFFU);
    out_buf[2] = (uint8_t)((timestamp_fc >> 16) & 0xFFU);
    out_buf[3] = (uint8_t)((timestamp_fc >> 24) & 0xFFU);
    out_buf[4] = (uint8_t)(duration & 0xFFU);
    out_buf[5] = (uint8_t)((duration >> 8) & 0xFFU);
    out_buf[6] = (uint8_t)(len_flag & 0xFFU);
    out_buf[7] = (uint8_t)((len_flag >> 8) & 0xFFU);

    memcpy(&out_buf[PM3_TRACE_HDR_LEN], data, data_len);

    uint8_t* pm3_parity = &out_buf[PM3_TRACE_HDR_LEN + data_len];
    memset(pm3_parity, 0, parity_len);

    for(size_t i = 0; i < data_len; i++) {
        uint8_t pbit = 0;
        if(parity) {
            pbit = (uint8_t)((parity[i / 8U] >> (i % 8U)) & 1U);
        } else {
            pbit = nfc_trace_odd_parity8(data[i]);
        }
        if(pbit) {
            pm3_parity[i / 8U] |= (uint8_t)(0x80U >> (i % 8U));
        }
    }

    return total_len;
}

#define NFC_TRACE_EXPORT_BUF_SIZE (512U)

typedef struct {
    File* file;
    bool write_ok;
    uint8_t buf[NFC_TRACE_EXPORT_BUF_SIZE];
    size_t buf_used;
} NfcTraceExportCtx;

static bool nfc_trace_export_flush(NfcTraceExportCtx* ctx) {
    if(ctx->buf_used == 0) {
        return true;
    }
    size_t to_write = ctx->buf_used;
    ctx->buf_used = 0;
    if(storage_file_write(ctx->file, ctx->buf, to_write) != to_write) {
        ctx->write_ok = false;
        return false;
    }
    return true;
}

static bool nfc_trace_export_write_cb(
    uint32_t timestamp_fc,
    bool is_response,
    size_t bits,
    const uint8_t* data,
    const uint8_t* parity,
    void* context) {
    NfcTraceExportCtx* ctx = context;
    uint8_t record[PM3_TRACE_MAX_RECORD_LEN];
    size_t len = nfc_trace_export_encode_record(
        timestamp_fc, is_response, bits, data, parity, record, sizeof(record));
    if(len == 0) return true;

    size_t offset = 0;
    while(offset < len) {
        size_t space = NFC_TRACE_EXPORT_BUF_SIZE - ctx->buf_used;
        size_t chunk = len - offset;
        if(chunk > space) {
            chunk = space;
        }
        memcpy(&ctx->buf[ctx->buf_used], &record[offset], chunk);
        ctx->buf_used += chunk;
        offset += chunk;

        if(ctx->buf_used == NFC_TRACE_EXPORT_BUF_SIZE) {
            if(!nfc_trace_export_flush(ctx)) {
                return false;
            }
        }
    }
    return true;
}

bool nfc_trace_export_save(NfcTrace* trace, Storage* storage, const char* card_name) {
    furi_assert(trace);
    furi_assert(storage);

    if(nfc_trace_count(trace) == 0) {
        return false;
    }

    storage_simply_mkdir(storage, NFC_TRACE_EXPORT_FOLDER);

    DateTime dt = {0};
    furi_hal_rtc_get_datetime(&dt);

    FuriString* path = furi_string_alloc();
    if(card_name && card_name[0] != '\0') {
        furi_string_printf(
            path,
            "%s/%s_%04u%02u%02u_%02u%02u%02u.trace",
            NFC_TRACE_EXPORT_FOLDER,
            card_name,
            dt.year,
            dt.month,
            dt.day,
            dt.hour,
            dt.minute,
            dt.second);
    } else {
        furi_string_printf(
            path,
            "%s/nfc_%04u%02u%02u_%02u%02u%02u.trace",
            NFC_TRACE_EXPORT_FOLDER,
            dt.year,
            dt.month,
            dt.day,
            dt.hour,
            dt.minute,
            dt.second);
    }

    File* file = storage_file_alloc(storage);
    bool ok = false;

    if(storage_file_open(file, furi_string_get_cstr(path), FSAM_WRITE, FSOM_CREATE_ALWAYS)) {
        NfcTraceExportCtx ctx = {
            .file = file,
            .write_ok = true,
            .buf_used = 0,
        };
        size_t written_records = nfc_trace_read_entries(trace, nfc_trace_export_write_cb, &ctx);
        if(ctx.write_ok && ctx.buf_used > 0) {
            nfc_trace_export_flush(&ctx);
        }
        storage_file_close(file);
        ok = ctx.write_ok && (written_records > 0);
        if(ok) {
            FURI_LOG_I(
                TAG, "Saved %zu trace frames to %s", written_records, furi_string_get_cstr(path));
        } else {
            FURI_LOG_E(TAG, "Failed writing trace to %s", furi_string_get_cstr(path));
        }
    } else {
        FURI_LOG_E(TAG, "Failed to open %s", furi_string_get_cstr(path));
    }

    storage_file_free(file);
    furi_string_free(path);
    return ok;
}
