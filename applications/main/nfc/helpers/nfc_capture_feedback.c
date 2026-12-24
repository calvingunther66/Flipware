#include "nfc_capture_feedback.h"

#include <stdio.h>

#define NFC_CAPTURE_POPUP_SUCCESS_MS (1500U)
#define NFC_CAPTURE_POPUP_ERROR_MS   (2000U)

const char* nfc_capture_feedback_get_badge(NfcTraceMode trace_mode, bool mfkey32_active) {
    if(trace_mode != NfcTraceModeOff && mfkey32_active) {
        return (trace_mode == NfcTraceModeWithParity) ? "TraceP+MFKey32" : "Trace+MFKey32";
    } else if(trace_mode == NfcTraceModeWithParity) {
        return "Trace: +Parity";
    } else if(trace_mode == NfcTraceModeOn) {
        return "Trace: ON";
    } else if(mfkey32_active) {
        return "MFKey32";
    }
    return NULL;
}

bool nfc_capture_feedback_should_show_popup(
    NfcTraceMode trace_mode,
    bool has_trace,
    size_t mfkey32_nonces) {
    return (has_trace && trace_mode != NfcTraceModeOff) || (mfkey32_nonces > 0);
}

void nfc_capture_feedback_format_popup(
    const NfcCaptureSaveResult* result,
    const char* trace_folder,
    NfcCapturePopupMeta* meta,
    char* text_buf,
    size_t text_buf_size) {
    const bool trace_attempted = result->trace_armed && (result->trace_frames > 0);
    const bool trace_failed = trace_attempted && !result->trace_save_ok;
    const bool trace_saved = trace_attempted && result->trace_save_ok;

    const bool mfkey_attempted = result->mfkey32_nonces > 0;
    const bool mfkey_failed = mfkey_attempted && !result->mfkey32_save_ok;
    const bool mfkey_saved = mfkey_attempted && result->mfkey32_save_ok;

    const char* folder = trace_folder ? trace_folder : "";

    if(trace_failed || mfkey_failed) {
        meta->header = "Save Failed";
        meta->is_error = true;
        meta->is_success = false;
        meta->timeout_ms = NFC_CAPTURE_POPUP_ERROR_MS;

        if(trace_failed && mfkey_failed) {
            snprintf(text_buf, text_buf_size, "SD write error\nTrace & MFKey32\nnot saved");
        } else if(trace_failed) {
            if(mfkey_saved) {
                snprintf(
                    text_buf,
                    text_buf_size,
                    "Trace SD error\nMFKey32: %zu saved",
                    result->mfkey32_nonces);
            } else {
                snprintf(
                    text_buf,
                    text_buf_size,
                    "Trace SD error\nFailed to save\n%zu %s",
                    result->trace_frames,
                    result->trace_frames == 1 ? "frame" : "frames");
            }
        } else {
            if(trace_saved) {
                snprintf(
                    text_buf,
                    text_buf_size,
                    "MFKey32 SD error\nTrace: %zu saved",
                    result->trace_frames);
            } else {
                snprintf(
                    text_buf,
                    text_buf_size,
                    "MFKey32 SD error\nFailed to save\n%zu %s",
                    result->mfkey32_nonces,
                    result->mfkey32_nonces == 1 ? "nonce" : "nonces");
            }
        }
    } else if(trace_saved && mfkey_saved) {
        meta->header = "Capture Saved";
        meta->is_error = false;
        meta->is_success = true;
        meta->timeout_ms = NFC_CAPTURE_POPUP_SUCCESS_MS;
        snprintf(
            text_buf,
            text_buf_size,
            "Trace: %zu %s\nMFKey32: %zu %s\n%s",
            result->trace_frames,
            result->trace_frames == 1 ? "frame" : "frames",
            result->mfkey32_nonces,
            result->mfkey32_nonces == 1 ? "nonce" : "nonces",
            folder);
    } else if(trace_saved) {
        meta->header = "Trace Saved";
        meta->is_error = false;
        meta->is_success = true;
        meta->timeout_ms = NFC_CAPTURE_POPUP_SUCCESS_MS;
        snprintf(
            text_buf,
            text_buf_size,
            "%zu %s saved\n%s",
            result->trace_frames,
            result->trace_frames == 1 ? "frame" : "frames",
            folder);
    } else if(mfkey_saved) {
        meta->is_error = false;
        meta->is_success = true;
        meta->timeout_ms = NFC_CAPTURE_POPUP_SUCCESS_MS;
        if(result->trace_armed) {
            meta->header = "Capture Saved";
            snprintf(
                text_buf,
                text_buf_size,
                "MFKey32: %zu %s\nTrace: 0 frames",
                result->mfkey32_nonces,
                result->mfkey32_nonces == 1 ? "nonce" : "nonces");
        } else {
            meta->header = "MFKey32 Saved";
            snprintf(
                text_buf,
                text_buf_size,
                "%zu %s saved\n.mfkey32.log",
                result->mfkey32_nonces,
                result->mfkey32_nonces == 1 ? "nonce" : "nonces");
        }
    } else {
        meta->header = "No Trace Frames";
        meta->is_error = false;
        meta->is_success = false;
        meta->timeout_ms = NFC_CAPTURE_POPUP_SUCCESS_MS;
        snprintf(text_buf, text_buf_size, "0 frames captured\n%s", folder);
    }
}
