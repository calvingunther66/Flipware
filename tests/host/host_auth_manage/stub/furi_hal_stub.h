#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// furi_hal_bt.h
bool furi_hal_bt_is_alive(void);

// furi_hal_crypto.h
#define FURI_HAL_CRYPTO_ENCLAVE_UNIQUE_KEY_SLOT 11
bool furi_hal_crypto_enclave_ensure_key(uint8_t slot);
bool furi_hal_crypto_enclave_load_key(uint8_t slot, const uint8_t* iv);
bool furi_hal_crypto_enclave_unload_key(uint8_t slot);
bool furi_hal_crypto_encrypt(const uint8_t* input, uint8_t* output, size_t size);

// furi_hal_random.h
uint32_t furi_hal_random_get(void);
void furi_hal_random_fill_buf(uint8_t* buf, uint32_t len);

// furi_hal_rtc.h
typedef enum {
    FuriHalRtcRegisterHostAuthEpoch = 1,
    FuriHalRtcRegisterHostAuthCounter = 2,
    FuriHalRtcRegisterHostAuthFails = 3,
    FuriHalRtcRegisterHostAuthFailTime = 4,
    FuriHalRtcRegisterMAX = 5,
} FuriHalRtcRegister;

uint32_t furi_hal_rtc_get_register(FuriHalRtcRegister reg);
void furi_hal_rtc_set_register(FuriHalRtcRegister reg, uint32_t value);
uint32_t furi_hal_rtc_get_timestamp(void);

// furi_hal_version.h
const uint8_t* furi_hal_version_uid(void);
