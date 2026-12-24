#include "../nfc_app_i.h"

#include <nfc/protocols/mf_classic/mf_classic.h>
#include <string.h>

#define TAG                          "NfcKeyDict"
#define NFC_KEY_DICT_IMPORT_MAX_KEYS (MF_CLASSIC_TOTAL_SECTORS_MAX * 2)

typedef struct {
    uint8_t keys[NFC_KEY_DICT_IMPORT_MAX_KEYS][MF_CLASSIC_KEY_SIZE];
    bool present[NFC_KEY_DICT_IMPORT_MAX_KEYS];
    size_t count;
} NfcKeyDictImportCandidates;

static void nfc_scene_key_dict_import_popup_callback(void* context) {
    NfcApp* instance = context;
    view_dispatcher_send_custom_event(instance->view_dispatcher, NfcCustomEventViewExit);
}

static void nfc_scene_key_dict_import_add_candidate(
    NfcKeyDictImportCandidates* candidates,
    const uint8_t key[MF_CLASSIC_KEY_SIZE]) {
    for(size_t i = 0; i < candidates->count; i++) {
        if(memcmp(candidates->keys[i], key, MF_CLASSIC_KEY_SIZE) == 0) {
            return;
        }
    }

    furi_check(candidates->count < NFC_KEY_DICT_IMPORT_MAX_KEYS);
    memcpy(candidates->keys[candidates->count], key, MF_CLASSIC_KEY_SIZE);
    candidates->present[candidates->count] = false;
    candidates->count++;
}

void nfc_scene_key_dict_import_on_enter(void* context) {
    NfcApp* instance = context;
    const MfClassicData* mfc_data =
        nfc_device_get_data(instance->nfc_device, NfcProtocolMfClassic);
    const NfcKeyDict* dict = nfc_key_dict(NfcKeyDictTypeMfClassic);
    furi_check(dict->key_size == MF_CLASSIC_KEY_SIZE);

    const uint8_t num_sectors = mf_classic_get_total_sectors_num(mfc_data->type);
    furi_check(num_sectors <= MF_CLASSIC_TOTAL_SECTORS_MAX);

    NfcKeyDictImportCandidates candidates;
    candidates.count = 0;

    for(uint8_t i = 0; i < num_sectors; i++) {
        const MfClassicSectorTrailer* sec_tr =
            mf_classic_get_sector_trailer_by_sector(mfc_data, i);

        if(FURI_BIT(mfc_data->key_a_mask, i)) {
            nfc_scene_key_dict_import_add_candidate(&candidates, sec_tr->key_a.data);
        }

        if(FURI_BIT(mfc_data->key_b_mask, i)) {
            nfc_scene_key_dict_import_add_candidate(&candidates, sec_tr->key_b.data);
        }
    }

    size_t added_keys = 0;
    bool write_error = false;

    if(candidates.count > 0) {
        KeysDict* user_dict =
            keys_dict_alloc(dict->user_path, KeysDictModeOpenAlways, dict->key_size);

        size_t remaining = candidates.count;
        uint8_t dict_key[MF_CLASSIC_KEY_SIZE];

        if(keys_dict_rewind(user_dict)) {
            while(remaining > 0 && keys_dict_get_next_key(user_dict, dict_key, dict->key_size)) {
                for(size_t i = 0; i < candidates.count; i++) {
                    if(!candidates.present[i] &&
                       memcmp(candidates.keys[i], dict_key, MF_CLASSIC_KEY_SIZE) == 0) {
                        candidates.present[i] = true;
                        remaining--;
                        break;
                    }
                }
            }
        }

        if(remaining > 0) {
            for(size_t i = 0; i < candidates.count; i++) {
                if(candidates.present[i]) {
                    continue;
                }

                if(!keys_dict_add_key(user_dict, candidates.keys[i], dict->key_size)) {
                    write_error = true;
                    break;
                }

                added_keys++;
            }
        }

        keys_dict_free(user_dict);
    }

    Popup* popup = instance->popup;
    if(write_error) {
        FURI_LOG_E(TAG, "Failed to add a key to %s", dict->user_path);
        notification_message(instance->notifications, &sequence_error);
        nfc_text_store_set(
            instance, "SD write error\n%zu %s added", added_keys, added_keys == 1 ? "key" : "keys");
        popup_set_icon(popup, 83, 22, &I_WarningDolphinFlip_45x42);
        popup_set_header(popup, "Dict Save Failed", 64, 3, AlignCenter, AlignTop);
        popup_set_timeout(popup, 2000);
    } else {
        if(added_keys > 0) {
            dolphin_deed(DolphinDeedNfcKeyAdd);
            notification_message(instance->notifications, &sequence_success);
        }
        nfc_text_store_set(
            instance, "%zu %s added\nto user dict", added_keys, added_keys == 1 ? "key" : "keys");
        popup_set_icon(popup, 87, 22, &I_Keychain_39x36);
        popup_set_header(
            popup, added_keys > 0 ? "Keys Saved" : "No New Keys", 64, 3, AlignCenter, AlignTop);
        popup_set_timeout(popup, 1500);
    }

    popup_set_text(popup, instance->text_store, 4, 24, AlignLeft, AlignTop);
    popup_set_context(popup, instance);
    popup_set_callback(popup, nfc_scene_key_dict_import_popup_callback);
    popup_enable_timeout(popup);
    view_dispatcher_switch_to_view(instance->view_dispatcher, NfcViewPopup);
}

bool nfc_scene_key_dict_import_on_event(void* context, SceneManagerEvent event) {
    NfcApp* instance = context;
    bool consumed = false;

    if(event.type == SceneManagerEventTypeCustom) {
        if(event.event == NfcCustomEventViewExit) {
            consumed = scene_manager_previous_scene(instance->scene_manager);
        }
    }

    return consumed;
}

void nfc_scene_key_dict_import_on_exit(void* context) {
    NfcApp* instance = context;

    popup_reset(instance->popup);
    nfc_text_store_clear(instance);
}
