#pragma once

#include "nfc_trace.h"
#include <storage/storage.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NFC_TRACE_EXPORT_FOLDER EXT_PATH("nfc/traces")

/**
 * @brief Encode a single frame into Proxmark3 .trace binary format.
 *
 * Output layout (packed, little-endian):
 *   - uint32_t timestamp_fc
 *   - uint16_t duration_fc
 *   - uint16_t data_len (bits 0..14) | is_response (bit 15)
 *   - uint8_t  frame[data_len]
 *   - uint8_t  parity[(data_len + 7) / 8] (MSB-first parity bits)
 *
 * @param[in]  timestamp_fc frame timestamp in carrier cycles.
 * @param[in]  is_response  true for tag TX, false for reader RX.
 * @param[in]  bits         frame length in bits.
 * @param[in]  data         frame bytes ((bits + 7) / 8 bytes).
 * @param[in]  parity       LSB-first packed parity bytes, or NULL to compute odd parity.
 * @param[out] out_buf      destination buffer (must hold at least 8 + data_len + parity_len).
 * @param[in]  out_cap      capacity of out_buf in bytes.
 * @return number of bytes written, or 0 on invalid input / insufficient capacity.
 */
size_t nfc_trace_export_encode_record(
    uint32_t timestamp_fc,
    bool is_response,
    size_t bits,
    const uint8_t* data,
    const uint8_t* parity,
    uint8_t* out_buf,
    size_t out_cap);

/**
 * @brief Flush all captured trace frames from an NfcTrace buffer to a timestamped
 *        Proxmark3 .trace file under EXT_PATH("nfc/traces").
 *
 * @param[in,out] trace     NfcTrace ring buffer containing trace entries.
 * @param[in]     storage   open Storage record handle.
 * @param[in]     card_name optional card filename prefix (may be NULL or empty).
 * @return true if a .trace file was written successfully, false otherwise.
 */
bool nfc_trace_export_save(NfcTrace* trace, Storage* storage, const char* card_name);

#ifdef __cplusplus
}
#endif
