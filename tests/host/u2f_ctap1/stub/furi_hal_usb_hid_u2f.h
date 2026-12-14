#pragma once
#include <stdint.h>

#define HID_U2F_PACKET_LEN 64

typedef enum {
    HidU2fDisconnected,
    HidU2fConnected,
    HidU2fRequest,
} HidU2fEvent;

typedef void (*HidU2fCallback)(HidU2fEvent ev, void* context);

void furi_hal_hid_u2f_set_callback(HidU2fCallback cb, void* ctx);
uint32_t furi_hal_hid_u2f_get_request(uint8_t* buff);
void furi_hal_hid_u2f_send_response(uint8_t* buff, uint32_t len);
