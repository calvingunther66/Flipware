#pragma once
#include <stdint.h>
#include <stdbool.h>

#ifndef FURI_HAL_BT_ADV_NAME_LENGTH
#define FURI_HAL_BT_ADV_NAME_LENGTH 18
#endif
#ifndef GAP_MAC_ADDR_SIZE
#define GAP_MAC_ADDR_SIZE 6
#endif

typedef enum {
    GapPairingNone,
    GapPairingPinCodeShow,
    GapPairingPinCodeVerifyYesNo,
    GapPairingNoneNoMitm,
} GapPairing;

typedef struct FuriHalBleProfileTemplate FuriHalBleProfileTemplate;
