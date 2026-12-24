#pragma once

#include <lib/nfc/nfc.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool trace_armed;
    size_t trace_frames;
    bool trace_save_ok;
    size_t mfkey32_nonces;
    bool mfkey32_save_ok;
} NfcCaptureSaveResult;

typedef struct {
    const char* header;
    bool is_error;
    bool is_success;
    uint32_t timeout_ms;
} NfcCapturePopupMeta;

const char* nfc_capture_feedback_get_badge(NfcTraceMode trace_mode, bool mfkey32_active);

bool nfc_capture_feedback_should_show_popup(
    NfcTraceMode trace_mode,
    bool has_trace,
    size_t mfkey32_nonces);

void nfc_capture_feedback_format_popup(
    const NfcCaptureSaveResult* result,
    const char* trace_folder,
    NfcCapturePopupMeta* meta,
    char* text_buf,
    size_t text_buf_size);

#ifdef __cplusplus
}
#endif
