#pragma once

typedef struct Nfc Nfc;

typedef enum {
    NfcProtocolIso14443_3a,
    NfcProtocolMfClassic,
    NfcProtocolNum,
} NfcProtocol;
