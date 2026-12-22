#pragma once

#include "nfc.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NFC_TRACE_BUFFER_SIZE     (8192U)
#define NFC_TRACE_MAX_FRAME_BYTES (256U)

typedef struct NfcTrace NfcTrace;

NfcTrace* nfc_trace_alloc(void);

void nfc_trace_free(NfcTrace* instance);

void nfc_trace_reset(NfcTrace* instance);

void nfc_trace_append(
    NfcTrace* instance,
    uint32_t timestamp_fc,
    bool is_response,
    const uint8_t* data,
    const uint8_t* parity,
    size_t bits);

size_t nfc_trace_read_entries(NfcTrace* instance, NfcTraceReadCallback callback, void* context);

size_t nfc_trace_count(const NfcTrace* instance);

#ifdef __cplusplus
}
#endif
