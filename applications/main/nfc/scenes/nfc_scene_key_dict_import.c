#include "../nfc_app_i.h"

#include <nfc/protocols/mf_classic/mf_classic.h>

#define TAG "NfcKeyDict"

static void nfc_scene_key_dict_import_popup_callback(void* context) {
    NfcApp* instance = context;
    view_dispatcher_send_custom_event(instance->view_dispatcher, NfcCustomEventViewExit);
}

static bool nfc_scene_key_dict_import_try_add_key(
    KeysDict* user_dict,
    const uint8_t* key,
    size_t key_size,
    size_t* added_keys) {
    if(keys_dict_is_key_present(user_dict, key, key_size)) {
        return true;
    }

    if(!keys_dict_add_key(user_dict, key, key_size)) {
        return false;
    }

    (*added_keys)++;
    return true;
}

void nfc_scene_key_dict_import_on_enter(void* context) {
    NfcApp* instance = context;
    const MfClassicData* mfc_data =
        nfc_device_get_data(instance->nfc_device, NfcProtocolMfClassic);
    const NfcKeyDict* dict = nfc_key_dict(NfcKeyDictTypeMfClassic);

    KeysDict* user_dict = keys_dict_alloc(dict->user_path, KeysDictModeOpenAlways, dict->key_size);

    const uint8_t num_sectors = mf_classic_get_total_sectors_num(mfc_data->type);
    size_t added_keys = 0;
    bool write_error = false;

    for(uint8_t i = 0; i < num_sectors; i++) {
        const MfClassicSectorTrailer* sec_tr =
            mf_classic_get_sector_trailer_by_sector(mfc_data, i);

        if(FURI_BIT(mfc_data->key_a_mask, i)) {
            if(!nfc_scene_key_dict_import_try_add_key(
                   user_dict, sec_tr->key_a.data, dict->key_size, &added_keys)) {
                write_error = true;
                break;
            }
        }

        if(FURI_BIT(mfc_data->key_b_mask, i)) {
            if(!nfc_scene_key_dict_import_try_add_key(
                   user_dict, sec_tr->key_b.data, dict->key_size, &added_keys)) {
                write_error = true;
                break;
            }
        }
    }

    keys_dict_free(user_dict);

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
