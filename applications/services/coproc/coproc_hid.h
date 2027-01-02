/**
 * @file coproc_hid.h
 * @brief A keyboard and mouse on the Video Game Module's own USB-C port.
 *
 * The computer that the module is plugged into sees them; the Flipper's USB
 * port stays free for something else. Keys and buttons are numbered as in
 * furi_hal_usb_hid.h: a key can have modifiers in its high byte.
 *
 * Each function waits until the computer has taken the report, so that the
 * delays of a script are those that the computer sees. They return false when
 * there is no module with Flipware's firmware, or no computer on its port.
 * They are inline, so that they take up space only in the apps that use them.
 */
#pragma once

#include "coproc.h"

#ifdef __cplusplus
extern "C" {
#endif

#define COPROC_HID_TIMEOUT_MS (1000UL)

/** @brief A job of a few records, to be sent together. */
typedef struct {
    uint8_t data[64];
    size_t size;
} CoprocHidJob;

static inline void coproc_hid_add(
    CoprocHidJob* job,
    CoprocHidCmd cmd,
    uint8_t size,
    uint8_t first,
    uint8_t second) {
    if(job->size + 5 > sizeof(job->data)) return;
    uint8_t* record = job->data + job->size;
    record[0] = cmd;
    record[1] = size;
    record[2] = 0;
    record[3] = first;
    record[4] = second;
    job->size += 3 + size;
}

/** @param[out] leds the computer's keyboard lights; NULL if not asked for */
static inline bool coproc_hid_run(Coproc* coproc, const CoprocHidJob* job, uint8_t* leds) {
    uint8_t result[2] = {1, 0};
    size_t result_size = sizeof(result);
    if(!coproc_supports(coproc, CoprocTaskHidInject) ||
       !coproc_run(
           coproc,
           CoprocTaskHidInject,
           job->data,
           job->size,
           result,
           &result_size,
           COPROC_HID_TIMEOUT_MS,
           NULL) ||
       !result_size) {
        return false;
    }
    if(leds) *leds = result_size > 1 ? result[1] : 0;
    return result[0] == 0;
}

/** @brief Whether a computer is on the module's USB port and awake. */
static inline bool coproc_hid_is_connected(Coproc* coproc) {
    CoprocHidJob job;
    job.size = 0;
    coproc_hid_add(&job, CoprocHidCmdStatus, 0, 0, 0);
    return coproc_hid_run(coproc, &job, NULL);
}

/** @brief HID_KB_LED_* bits. 0 as well if the module's firmware can't tell. */
static inline uint8_t coproc_hid_leds(Coproc* coproc) {
    CoprocHidJob job;
    job.size = 0;
    uint8_t leds = 0;
    coproc_hid_add(&job, CoprocHidCmdLeds, 0, 0, 0);
    coproc_hid_run(coproc, &job, &leds);
    return leds;
}

/** @brief Press or release a key, with the modifiers in its high byte. */
static inline bool coproc_hid_key(Coproc* coproc, uint16_t button, bool press) {
    CoprocHidJob job;
    job.size = 0;
    const uint8_t key = button & 0xFF;
    // Modifiers go down before the key, and up after it
    if(!press && key) coproc_hid_add(&job, CoprocHidCmdKeyRelease, 2, key, 0);
    for(uint8_t i = 0; i < 8; i++) {
        if(button & (0x100U << i)) {
            coproc_hid_add(
                &job, press ? CoprocHidCmdKeyPress : CoprocHidCmdKeyRelease, 2, 0xE0 + i, 0);
        }
    }
    if(press && key) coproc_hid_add(&job, CoprocHidCmdKeyPress, 2, key, 0);
    return coproc_hid_run(coproc, &job, NULL);
}

/** @brief Press or release a media key. */
static inline bool coproc_hid_consumer(Coproc* coproc, uint16_t usage, bool press) {
    CoprocHidJob job;
    job.size = 0;
    coproc_hid_add(
        &job,
        press ? CoprocHidCmdConsumerPress : CoprocHidCmdConsumerRelease,
        2,
        usage & 0xFF,
        usage >> 8);
    return coproc_hid_run(coproc, &job, NULL);
}

/** @brief Press or release mouse buttons. @param[in] buttons HidMouseButtons bits */
static inline bool coproc_hid_mouse_button(Coproc* coproc, uint8_t buttons, bool press) {
    CoprocHidJob job;
    job.size = 0;
    for(uint8_t i = 0; i < 3; i++) {
        if(buttons & (1U << i)) coproc_hid_add(&job, CoprocHidCmdMouseButton, 2, i, press);
    }
    return coproc_hid_run(coproc, &job, NULL);
}

static inline bool coproc_hid_mouse_move(Coproc* coproc, int8_t dx, int8_t dy) {
    CoprocHidJob job;
    job.size = 0;
    coproc_hid_add(&job, CoprocHidCmdMouseMove, 2, (uint8_t)dx, (uint8_t)dy);
    return coproc_hid_run(coproc, &job, NULL);
}

static inline bool coproc_hid_mouse_scroll(Coproc* coproc, int8_t delta) {
    CoprocHidJob job;
    job.size = 0;
    coproc_hid_add(&job, CoprocHidCmdMouseScroll, 1, (uint8_t)delta, 0);
    return coproc_hid_run(coproc, &job, NULL);
}

/** @brief Release all keys, media keys and mouse buttons. */
static inline bool coproc_hid_release_all(Coproc* coproc) {
    CoprocHidJob job;
    job.size = 0;
    coproc_hid_add(&job, CoprocHidCmdReleaseAll, 0, 0, 0);
    return coproc_hid_run(coproc, &job, NULL);
}

#ifdef __cplusplus
}
#endif
