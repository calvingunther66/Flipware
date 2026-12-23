#pragma once

#include <stdbool.h>
#include <lib/nfc/protocols/mf_classic/mf_classic_listener.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    MfClassicListenerPrngMode mfc_prng_mode;
} NfcSettings;

NfcSettings* nfc_settings_alloc(void);

void nfc_settings_free(NfcSettings* instance);

void nfc_settings_load(NfcSettings* instance);

bool nfc_settings_save(const NfcSettings* instance);

const char* nfc_settings_get_mfc_prng_mode_name(MfClassicListenerPrngMode mode);

const char* nfc_settings_get_mfc_prng_mode_short_name(MfClassicListenerPrngMode mode);

#ifdef __cplusplus
}
#endif
