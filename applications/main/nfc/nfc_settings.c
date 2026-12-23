#include "nfc_settings.h"

#include <furi.h>
#include <storage/storage.h>
#include <flipper_format/flipper_format.h>

#define TAG "NfcSettings"

#define NFC_SETTINGS_FOLDER       EXT_PATH("nfc")
#define NFC_SETTINGS_PATH         NFC_SETTINGS_FOLDER "/.nfc.settings"
#define NFC_SETTINGS_FILE_TYPE    "Flipper NFC Settings File"
#define NFC_SETTINGS_FILE_VERSION (1U)

#define NFC_SETTINGS_FIELD_MFC_PRNG_MODE "MfcPrngMode"

static const char* const nfc_settings_mfc_prng_mode_names[MfClassicListenerPrngModeNum] = {
    [MfClassicListenerPrngModeHard] = "Hard",
    [MfClassicListenerPrngModeWeak] = "Weak",
    [MfClassicListenerPrngModeStatic] = "Static",
    [MfClassicListenerPrngModeStaticEncrypted] = "Static Encrypted",
};

static const char* const nfc_settings_mfc_prng_mode_short_names[MfClassicListenerPrngModeNum] = {
    [MfClassicListenerPrngModeHard] = "Hard",
    [MfClassicListenerPrngModeWeak] = "Weak",
    [MfClassicListenerPrngModeStatic] = "Static",
    [MfClassicListenerPrngModeStaticEncrypted] = "Static Enc",
};

NfcSettings* nfc_settings_alloc(void) {
    NfcSettings* instance = calloc(1, sizeof(NfcSettings));
    instance->mfc_prng_mode = MfClassicListenerPrngModeHard;
    return instance;
}

void nfc_settings_free(NfcSettings* instance) {
    furi_assert(instance);
    free(instance);
}

void nfc_settings_load(NfcSettings* instance) {
    furi_assert(instance);

    instance->mfc_prng_mode = MfClassicListenerPrngModeHard;

    Storage* storage = furi_record_open(RECORD_STORAGE);
    FlipperFormat* fff_data_file = flipper_format_file_alloc(storage);
    FuriString* temp_str = furi_string_alloc();
    uint32_t config_version = 0;

    if(FSE_OK == storage_sd_status(storage) &&
       flipper_format_file_open_existing(fff_data_file, NFC_SETTINGS_PATH)) {
        do {
            if(!flipper_format_read_header(fff_data_file, temp_str, &config_version)) break;
            if((strcmp(furi_string_get_cstr(temp_str), NFC_SETTINGS_FILE_TYPE) != 0) ||
               (config_version != NFC_SETTINGS_FILE_VERSION)) {
                break;
            }

            uint32_t prng_mode = MfClassicListenerPrngModeHard;
            if(flipper_format_read_uint32(
                   fff_data_file, NFC_SETTINGS_FIELD_MFC_PRNG_MODE, &prng_mode, 1)) {
                if(prng_mode < MfClassicListenerPrngModeNum) {
                    instance->mfc_prng_mode = (MfClassicListenerPrngMode)prng_mode;
                }
            }
        } while(false);
    }

    furi_string_free(temp_str);
    flipper_format_file_close(fff_data_file);
    flipper_format_free(fff_data_file);
    furi_record_close(RECORD_STORAGE);
}

bool nfc_settings_save(const NfcSettings* instance) {
    furi_assert(instance);

    bool saved = false;
    Storage* storage = furi_record_open(RECORD_STORAGE);
    FlipperFormat* file = flipper_format_file_alloc(storage);

    do {
        if(FSE_OK != storage_sd_status(storage)) {
            break;
        }

        storage_simply_mkdir(storage, NFC_SETTINGS_FOLDER);

        if(!flipper_format_file_open_always(file, NFC_SETTINGS_PATH)) break;
        if(!flipper_format_write_header_cstr(
               file, NFC_SETTINGS_FILE_TYPE, NFC_SETTINGS_FILE_VERSION)) {
            break;
        }

        uint32_t prng_mode = instance->mfc_prng_mode;
        if(!flipper_format_write_uint32(file, NFC_SETTINGS_FIELD_MFC_PRNG_MODE, &prng_mode, 1)) {
            break;
        }

        saved = true;
    } while(false);

    if(!saved) {
        FURI_LOG_E(TAG, "Error saving file %s", NFC_SETTINGS_PATH);
    }

    flipper_format_file_close(file);
    flipper_format_free(file);
    furi_record_close(RECORD_STORAGE);

    return saved;
}

const char* nfc_settings_get_mfc_prng_mode_name(MfClassicListenerPrngMode mode) {
    if(mode >= MfClassicListenerPrngModeNum) {
        mode = MfClassicListenerPrngModeHard;
    }
    return nfc_settings_mfc_prng_mode_names[mode];
}

const char* nfc_settings_get_mfc_prng_mode_short_name(MfClassicListenerPrngMode mode) {
    if(mode >= MfClassicListenerPrngModeNum) {
        mode = MfClassicListenerPrngModeHard;
    }
    return nfc_settings_mfc_prng_mode_short_names[mode];
}
