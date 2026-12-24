#pragma once

#include <nfc/nfc.h>

typedef struct NfcDevice NfcDevice;

typedef enum {
    NfcDeviceNameTypeShort,
    NfcDeviceNameTypeFull,
} NfcDeviceNameType;

const void* nfc_device_get_data(const NfcDevice* instance, NfcProtocol protocol);
const char* nfc_device_get_name(const NfcDevice* instance, NfcDeviceNameType name_type);
void nfc_device_copy_data(const NfcDevice* instance, NfcProtocol protocol, void* data);
void nfc_device_set_data(NfcDevice* instance, NfcProtocol protocol, const void* data);
