#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define FURI_HAL_CRYPTO_ENCLAVE_UNIQUE_KEY_SLOT 1
#define __REV(x)                                __builtin_bswap32(x)

typedef enum {
    FuriHalRtcFlagLock = (1 << 2),
} FuriHalRtcFlag;

typedef struct FuriHalUsbInterface {
    int dummy;
} FuriHalUsbInterface;

extern FuriHalUsbInterface usb_hid_u2f;

bool furi_hal_rtc_is_flag_set(FuriHalRtcFlag flag);
FuriHalUsbInterface* furi_hal_usb_get_config(void);
bool furi_hal_usb_set_config(FuriHalUsbInterface* new_if, void* ctx);

bool furi_hal_crypto_enclave_ensure_key(uint8_t slot);
bool furi_hal_crypto_enclave_load_key(uint8_t slot, const uint8_t* iv);
void furi_hal_crypto_enclave_unload_key(uint8_t slot);
bool furi_hal_crypto_encrypt(const uint8_t* input, uint8_t* output, size_t size);
bool furi_hal_crypto_decrypt(const uint8_t* input, uint8_t* output, size_t size);
