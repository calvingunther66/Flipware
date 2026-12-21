#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

void furi_delay_us(uint32_t microseconds);
void furi_delay_ms(uint32_t milliseconds);

typedef void (*FuriHalRfidReadCaptureCallback)(bool level, uint32_t duration, void* context);

void furi_hal_rfid_pins_reset(void);
void furi_hal_rfid_pin_pull_release(void);
void furi_hal_rfid_pin_pull_pulldown(void);
void furi_hal_rfid_tim_read_start(float freq, float duty_cycle);
void furi_hal_rfid_tim_read_pause(void);
void furi_hal_rfid_tim_read_continue(void);
void furi_hal_rfid_tim_read_stop(void);
void furi_hal_rfid_tim_read_capture_start(FuriHalRfidReadCaptureCallback callback, void* context);
void furi_hal_rfid_tim_read_capture_stop(void);
