#pragma once

#include <nfc/nfc.h>
#include <nfc/protocols/mf_classic/mf_classic.h>
#include <stdbool.h>

typedef struct NfcDevice {
    MfClassicData data;
} NfcDevice;

const void* nfc_device_get_data(const NfcDevice* instance, NfcProtocol protocol);
bool nfc_device_copy_data(const NfcDevice* instance, NfcProtocol protocol, void* data);
void nfc_device_set_data(NfcDevice* instance, NfcProtocol protocol, const void* data);
