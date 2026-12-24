#include <assert.h>
#include <stdio.h>
#include <string.h>

#include <applications/main/nfc/helpers/nfc_capture_feedback.h>

static void test_capture_badges(void) {
    assert(nfc_capture_feedback_get_badge(NfcTraceModeOff, false) == NULL);
    assert(strcmp(nfc_capture_feedback_get_badge(NfcTraceModeOff, true), "MFKey32") == 0);
    assert(strcmp(nfc_capture_feedback_get_badge(NfcTraceModeOn, false), "Trace: ON") == 0);
    assert(
        strcmp(nfc_capture_feedback_get_badge(NfcTraceModeWithParity, false), "Trace: +Parity") ==
        0);
    assert(strcmp(nfc_capture_feedback_get_badge(NfcTraceModeOn, true), "Trace+MFKey32") == 0);
    assert(
        strcmp(nfc_capture_feedback_get_badge(NfcTraceModeWithParity, true), "TraceP+MFKey32") ==
        0);
}

static void test_should_show_popup(void) {
    // Normal exit: trace off, 0 nonces -> instant exit (no popup)
    assert(!nfc_capture_feedback_should_show_popup(NfcTraceModeOff, false, 0));
    assert(!nfc_capture_feedback_should_show_popup(NfcTraceModeOff, true, 0));
    // Trace armed without allocated trace (e.g., protocol init failed) -> no popup
    assert(!nfc_capture_feedback_should_show_popup(NfcTraceModeOn, false, 0));
    // Trace armed with allocated trace -> show popup even with 0 nonces
    assert(nfc_capture_feedback_should_show_popup(NfcTraceModeOn, true, 0));
    assert(nfc_capture_feedback_should_show_popup(NfcTraceModeWithParity, true, 0));
    // MFKey32 nonces collected -> show popup even when trace is off
    assert(nfc_capture_feedback_should_show_popup(NfcTraceModeOff, false, 1));
    assert(nfc_capture_feedback_should_show_popup(NfcTraceModeOn, true, 3));
}

static void test_format_trace_only_outcomes(void) {
    char buf[129];
    NfcCapturePopupMeta meta;

    // Saved multiple frames
    NfcCaptureSaveResult r_ok = {
        .trace_armed = true,
        .trace_frames = 42,
        .trace_save_ok = true,
        .mfkey32_nonces = 0,
        .mfkey32_save_ok = true,
    };
    nfc_capture_feedback_format_popup(&r_ok, "/ext/nfc/traces", &meta, buf, sizeof(buf));
    assert(!meta.is_error && meta.is_success);
    assert(meta.timeout_ms == 1500);
    assert(strcmp(meta.header, "Trace Saved") == 0);
    assert(strcmp(buf, "42 frames saved\n/ext/nfc/traces") == 0);

    // Saved 1 frame (singular grammar)
    r_ok.trace_frames = 1;
    nfc_capture_feedback_format_popup(&r_ok, "/ext/nfc/traces", &meta, buf, sizeof(buf));
    assert(strcmp(buf, "1 frame saved\n/ext/nfc/traces") == 0);

    // Zero frames captured
    NfcCaptureSaveResult r_zero = {
        .trace_armed = true,
        .trace_frames = 0,
        .trace_save_ok = true,
        .mfkey32_nonces = 0,
        .mfkey32_save_ok = true,
    };
    nfc_capture_feedback_format_popup(&r_zero, "/ext/nfc/traces", &meta, buf, sizeof(buf));
    assert(!meta.is_error && !meta.is_success);
    assert(strcmp(meta.header, "No Trace Frames") == 0);
    assert(strcmp(buf, "0 frames captured\n/ext/nfc/traces") == 0);

    // Trace SD write error
    NfcCaptureSaveResult r_err = {
        .trace_armed = true,
        .trace_frames = 12,
        .trace_save_ok = false,
        .mfkey32_nonces = 0,
        .mfkey32_save_ok = true,
    };
    nfc_capture_feedback_format_popup(&r_err, "/ext/nfc/traces", &meta, buf, sizeof(buf));
    assert(meta.is_error && !meta.is_success);
    assert(meta.timeout_ms == 2000);
    assert(strcmp(meta.header, "Save Failed") == 0);
    assert(strcmp(buf, "Trace SD error\nFailed to save\n12 frames") == 0);
}

static void test_format_mfkey32_and_combined_outcomes(void) {
    char buf[129];
    NfcCapturePopupMeta meta;

    // MFKey32 only saved
    NfcCaptureSaveResult r_mfk = {
        .trace_armed = false,
        .trace_frames = 0,
        .trace_save_ok = true,
        .mfkey32_nonces = 2,
        .mfkey32_save_ok = true,
    };
    nfc_capture_feedback_format_popup(&r_mfk, "/ext/nfc/traces", &meta, buf, sizeof(buf));
    assert(!meta.is_error && meta.is_success);
    assert(strcmp(meta.header, "MFKey32 Saved") == 0);
    assert(strcmp(buf, "2 nonces saved\n.mfkey32.log") == 0);

    // MFKey32 SD write error
    r_mfk.mfkey32_nonces = 1;
    r_mfk.mfkey32_save_ok = false;
    nfc_capture_feedback_format_popup(&r_mfk, "/ext/nfc/traces", &meta, buf, sizeof(buf));
    assert(meta.is_error && !meta.is_success);
    assert(strcmp(meta.header, "Save Failed") == 0);
    assert(strcmp(buf, "MFKey32 SD error\nFailed to save\n1 nonce") == 0);

    // Both saved
    NfcCaptureSaveResult r_both = {
        .trace_armed = true,
        .trace_frames = 10,
        .trace_save_ok = true,
        .mfkey32_nonces = 3,
        .mfkey32_save_ok = true,
    };
    nfc_capture_feedback_format_popup(&r_both, "/ext/nfc/traces", &meta, buf, sizeof(buf));
    assert(!meta.is_error && meta.is_success);
    assert(strcmp(meta.header, "Capture Saved") == 0);
    assert(strcmp(buf, "Trace: 10 frames\nMFKey32: 3 nonces\n/ext/nfc/traces") == 0);

    // Trace armed with 0 frames + MFKey32 saved
    NfcCaptureSaveResult r_zero_trace_mfk = {
        .trace_armed = true,
        .trace_frames = 0,
        .trace_save_ok = true,
        .mfkey32_nonces = 2,
        .mfkey32_save_ok = true,
    };
    nfc_capture_feedback_format_popup(
        &r_zero_trace_mfk, "/ext/nfc/traces", &meta, buf, sizeof(buf));
    assert(!meta.is_error && meta.is_success);
    assert(strcmp(meta.header, "Capture Saved") == 0);
    assert(strcmp(buf, "MFKey32: 2 nonces\nTrace: 0 frames") == 0);

    // Trace failed + MFKey32 saved
    r_both.trace_save_ok = false;
    nfc_capture_feedback_format_popup(&r_both, "/ext/nfc/traces", &meta, buf, sizeof(buf));
    assert(meta.is_error && !meta.is_success);
    assert(strcmp(buf, "Trace SD error\nMFKey32: 3 saved") == 0);

    // Trace saved + MFKey32 failed
    r_both.trace_save_ok = true;
    r_both.mfkey32_save_ok = false;
    nfc_capture_feedback_format_popup(&r_both, "/ext/nfc/traces", &meta, buf, sizeof(buf));
    assert(meta.is_error && !meta.is_success);
    assert(strcmp(buf, "MFKey32 SD error\nTrace: 10 saved") == 0);

    // Both failed
    r_both.trace_save_ok = false;
    r_both.mfkey32_save_ok = false;
    nfc_capture_feedback_format_popup(&r_both, "/ext/nfc/traces", &meta, buf, sizeof(buf));
    assert(meta.is_error && !meta.is_success);
    assert(strcmp(buf, "SD write error\nTrace & MFKey32\nnot saved") == 0);
}

int main(void) {
    test_capture_badges();
    test_should_show_popup();
    test_format_trace_only_outcomes();
    test_format_mfkey32_and_combined_outcomes();
    puts("nfc_capture_feedback: all tests passed");
    return 0;
}
