#pragma once

#include <furi.h>

typedef struct Nfc Nfc;

typedef enum {
    NfcProtocolMfUltralight,
    NfcProtocolMfClassic,
    NfcProtocolSlix,
    NfcProtocolType4Tag,
    NfcProtocolIso15693_3,
} NfcProtocol;
