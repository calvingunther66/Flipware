#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <lib/nfc/protocols/nfc_protocol.h>

typedef struct NfcDevice NfcDevice;

struct NfcDevice {
    NfcProtocol protocol;
    uint32_t card_id;
};

static inline NfcProtocol nfc_device_get_protocol(const NfcDevice* device) {
    return device->protocol;
}
