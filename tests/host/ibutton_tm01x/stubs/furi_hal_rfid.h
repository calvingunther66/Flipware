#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <furi_hal.h>

typedef void (*FuriHalRfidCompCallback)(bool level, void* context);

void furi_hal_rfid_pins_reset(void);
void furi_hal_rfid_pin_pull_pulldown(void);
void furi_hal_rfid_comp_set_callback(FuriHalRfidCompCallback callback, void* context);
void furi_hal_rfid_comp_start(void);
void furi_hal_rfid_comp_stop(void);
