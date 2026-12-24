#include "../subghz_i.h"
#include "subghz_scene_set_type.h"
#include "subghz_scene_start.h"
#include <furi_hal_subghz.h>

#define TAG "SubGhzSetFreq"

typedef enum {
    SubGhzSetFreqViewList,
    SubGhzSetFreqViewNumberInput,
    SubGhzSetFreqViewPopup,
} SubGhzSetFreqView;

typedef enum {
    SubGhzSetFreqIndexFrequency,
    SubGhzSetFreqIndexModulation,
    SubGhzSetFreqIndexContinue,
} SubGhzSetFreqIndex;

static SubGhzSetFreqView set_freq_view = SubGhzSetFreqViewList;
static uint32_t set_freq_manual_frequency = 0;

static void subghz_scene_set_freq_format_frequency(
    char* text_buf,
    size_t text_buf_size,
    uint32_t frequency) {
    if(frequency % 10000 != 0) {
        snprintf(
            text_buf,
            text_buf_size,
            "%lu.%03lu",
            frequency / 1000000,
            (frequency % 1000000) / 1000);
    } else {
        snprintf(
            text_buf,
            text_buf_size,
            "%lu.%02lu",
            frequency / 1000000,
            (frequency % 1000000) / 10000);
    }
}

static uint8_t
    subghz_scene_set_freq_find_frequency_index(uint32_t frequency, SubGhzSetting* setting) {
    size_t count = subghz_setting_get_frequency_count(setting);
    for(size_t i = 0; i < count; i++) {
        if(frequency == subghz_setting_get_frequency(setting, i)) {
            return (uint8_t)i;
        }
    }
    return (uint8_t)subghz_setting_get_frequency_default_index(setting);
}

static uint8_t
    subghz_scene_set_freq_find_preset_index(const char* preset_name, SubGhzSetting* setting) {
    if(preset_name) {
        size_t count = subghz_setting_get_preset_count(setting);
        for(size_t i = 0; i < count; i++) {
            if(strcmp(subghz_setting_get_preset_name(setting, i), preset_name) == 0) {
                return (uint8_t)i;
            }
        }
    }
    return 0;
}

static void subghz_scene_set_freq_set_frequency(VariableItem* item) {
    SubGhz* subghz = variable_item_get_context(item);
    uint8_t index = variable_item_get_current_value_index(item);
    SubGhzSetting* setting = subghz_txrx_get_setting(subghz->txrx);

    uint32_t frequency = subghz_setting_get_frequency(setting, index);
    subghz->gen_info->freq = frequency;

    char text_buf[12] = {0};
    subghz_scene_set_freq_format_frequency(text_buf, sizeof(text_buf), frequency);
    variable_item_set_current_value_text(item, text_buf);
}

static void subghz_scene_set_freq_set_preset(VariableItem* item) {
    SubGhz* subghz = variable_item_get_context(item);
    uint8_t index = variable_item_get_current_value_index(item);
    SubGhzSetting* setting = subghz_txrx_get_setting(subghz->txrx);

    const char* preset_name = subghz_setting_get_preset_name(setting, index);
    subghz->gen_info->mod = preset_name;
    variable_item_set_current_value_text(item, preset_name);
}

static void subghz_scene_set_freq_var_list_enter_callback(void* context, uint32_t index) {
    SubGhz* subghz = context;
    if(index == SubGhzSetFreqIndexFrequency) {
        view_dispatcher_send_custom_event(
            subghz->view_dispatcher, SubGhzCustomEventSceneSettingFrequency);
    } else if(index == SubGhzSetFreqIndexContinue) {
        view_dispatcher_send_custom_event(
            subghz->view_dispatcher, SubGhzCustomEventSceneSetFreqContinue);
    }
}

static void subghz_scene_set_freq_number_input_callback(void* context, int32_t number) {
    SubGhz* subghz = context;
    uint32_t frequency = (uint32_t)number * 1000;
    if(!furi_hal_subghz_is_frequency_valid(frequency)) {
        view_dispatcher_send_custom_event(
            subghz->view_dispatcher, SubGhzCustomEventNumberInputError);
        return;
    }
    set_freq_manual_frequency = frequency;
    view_dispatcher_send_custom_event(subghz->view_dispatcher, SubGhzCustomEventNumberInputDone);
}

static void subghz_scene_set_freq_popup_callback(void* context) {
    SubGhz* subghz = context;
    // Runs on the timer thread, so let the scene switch the view
    view_dispatcher_send_custom_event(subghz->view_dispatcher, SubGhzCustomEventNumberInputRetry);
}

static void subghz_scene_set_freq_continue(SubGhz* subghz) {
    uint32_t mode = scene_manager_get_scene_state(subghz->scene_manager, SubGhzSceneSetType);
    if(mode == SubmenuIndexAddManually) {
        subghz_scene_set_type_generate_protocol_from_infos(subghz);
    } else if(mode == SubmenuIndexAddManuallyAdvanced) {
        switch(subghz->gen_info->type) {
        case GenData: // Key (u64)
            scene_manager_next_scene(subghz->scene_manager, SubGhzSceneSetKey);
            break;
        case GenSecPlus1: // None
            subghz_scene_set_type_generate_protocol_from_infos(subghz);
            break;
        case GenFaacSLH: // Serial (u32), Button (u8), Counter (u32), Seed (u32)
        case GenKeeloq: // Serial (u32), Button (u8), Counter (u16)
        case GenCameAtomo: // Serial (u32), Counter (u16)
        case GenKeeloqSeed: // Serial (u32), Button (u8), Counter (u16), Seed (u32)
        case GenAlutechAt4n: // Serial (u32), Button (u8), Counter (u16)
        case GenSomfyTelis: // Serial (u32), Button (u8), Counter (u16)
        case GenSomfyKeytis: // Serial (u32), Button (u8), Counter (u16)
        case GenKingGatesStylo4k: // Serial (u32), Button (u8), Counter (u16)
        case GenBenincaARC: // Serial (u32), Button (u8), Counter (u32)
        case GenJarolift: // Serial (u32), Button (u4), Counter (u16)
        case GenDitecGOL4: // Serial (u32), Button (u4), Counter (u16)
        case GenNiceFlorS: // Serial (u32), Button (u8), Counter (u16)
        case GenSecPlus2: // Serial (u32), Button (u8), Counter (u32)
        case GenPhoenixV2: // Serial (u32), Counter (u16)
            scene_manager_next_scene(subghz->scene_manager, SubGhzSceneSetSerial);
            break;
        }
    }
}

void subghz_scene_set_freq_on_enter(void* context) {
    SubGhz* subghz = context;
    SubGhzSetting* setting = subghz_txrx_get_setting(subghz->txrx);
    VariableItemList* variable_item_list = subghz_get_variable_item_list(subghz);
    VariableItem* item;
    uint8_t value_index;

    set_freq_view = SubGhzSetFreqViewList;

    // Frequency
    item = variable_item_list_add(
        variable_item_list,
        "Frequency",
        subghz_setting_get_frequency_count(setting),
        subghz_scene_set_freq_set_frequency,
        subghz);
    value_index = subghz_scene_set_freq_find_frequency_index(subghz->gen_info->freq, setting);
    variable_item_set_current_value_index(item, value_index);
    char text_buf[12] = {0};
    subghz_scene_set_freq_format_frequency(text_buf, sizeof(text_buf), subghz->gen_info->freq);
    variable_item_set_current_value_text(item, text_buf);

    // Modulation
    item = variable_item_list_add(
        variable_item_list,
        "Modulation",
        subghz_setting_get_preset_count(setting),
        subghz_scene_set_freq_set_preset,
        subghz);
    value_index = subghz_scene_set_freq_find_preset_index(subghz->gen_info->mod, setting);
    variable_item_set_current_value_index(item, value_index);
    const char* preset_name = subghz_setting_get_preset_name(setting, value_index);
    subghz->gen_info->mod = preset_name;
    variable_item_set_current_value_text(item, preset_name);

    // Continue
    variable_item_list_add(variable_item_list, "Continue", 1, NULL, NULL);

    variable_item_list_set_enter_callback(
        variable_item_list, subghz_scene_set_freq_var_list_enter_callback, subghz);

    view_dispatcher_switch_to_view(subghz->view_dispatcher, SubGhzViewIdVariableItemList);
}

bool subghz_scene_set_freq_on_event(void* context, SceneManagerEvent event) {
    SubGhz* subghz = context;
    bool consumed = false;

    if(event.type == SceneManagerEventTypeCustom) {
        if(event.event == SubGhzCustomEventSceneSettingFrequency) {
            NumberInput* number_input = subghz_get_number_input(subghz);
            number_input_set_header_text(number_input, "Use kHz values, like 433920");
            number_input_set_result_callback(
                number_input,
                subghz_scene_set_freq_number_input_callback,
                subghz,
                (int32_t)(subghz->gen_info->freq / 1000),
                100000,
                999999);
            set_freq_view = SubGhzSetFreqViewNumberInput;
            view_dispatcher_switch_to_view(subghz->view_dispatcher, SubGhzViewIdNumberInput);
            consumed = true;
        } else if(event.event == SubGhzCustomEventNumberInputDone) {
            uint32_t frequency = set_freq_manual_frequency;
            if(furi_hal_subghz_is_frequency_valid(frequency)) {
                SubGhzSetting* setting = subghz_txrx_get_setting(subghz->txrx);
                subghz->gen_info->freq = frequency;

                VariableItem* freq_item = variable_item_list_get(
                    subghz->variable_item_list, SubGhzSetFreqIndexFrequency);
                char text_buf[12] = {0};
                subghz_scene_set_freq_format_frequency(text_buf, sizeof(text_buf), frequency);
                variable_item_set_current_value_index(
                    freq_item, subghz_scene_set_freq_find_frequency_index(frequency, setting));
                variable_item_set_current_value_text(freq_item, text_buf);
            }
            set_freq_view = SubGhzSetFreqViewList;
            view_dispatcher_switch_to_view(subghz->view_dispatcher, SubGhzViewIdVariableItemList);
            consumed = true;
        } else if(event.event == SubGhzCustomEventNumberInputError) {
            Popup* popup = subghz_get_popup(subghz);
            popup_set_header(popup, "Invalid frequency!", 64, 18, AlignCenter, AlignCenter);
            popup_set_text(
                popup,
                "Must be 281-361,\n"
                "378-481, 749-962 MHz",
                64,
                40,
                AlignCenter,
                AlignCenter);
            popup_set_callback(popup, subghz_scene_set_freq_popup_callback);
            popup_set_context(popup, subghz);
            popup_set_timeout(popup, 1500);
            popup_enable_timeout(popup);
            set_freq_view = SubGhzSetFreqViewPopup;
            view_dispatcher_switch_to_view(subghz->view_dispatcher, SubGhzViewIdPopup);
            consumed = true;
        } else if(event.event == SubGhzCustomEventNumberInputRetry) {
            // Back may have closed the popup before this event arrived
            if(set_freq_view == SubGhzSetFreqViewPopup) {
                set_freq_view = SubGhzSetFreqViewNumberInput;
                view_dispatcher_switch_to_view(subghz->view_dispatcher, SubGhzViewIdNumberInput);
            }
            consumed = true;
        } else if(event.event == SubGhzCustomEventSceneSetFreqContinue) {
            subghz_scene_set_freq_continue(subghz);
            consumed = true;
        }
    } else if(event.type == SceneManagerEventTypeBack) {
        if(set_freq_view == SubGhzSetFreqViewPopup) {
            if(subghz->popup) {
                popup_disable_timeout(subghz->popup);
            }
            set_freq_view = SubGhzSetFreqViewNumberInput;
            view_dispatcher_switch_to_view(subghz->view_dispatcher, SubGhzViewIdNumberInput);
            consumed = true;
        } else if(set_freq_view == SubGhzSetFreqViewNumberInput) {
            set_freq_view = SubGhzSetFreqViewList;
            view_dispatcher_switch_to_view(subghz->view_dispatcher, SubGhzViewIdVariableItemList);
            consumed = true;
        }
    }

    return consumed;
}

void subghz_scene_set_freq_on_exit(void* context) {
    SubGhz* subghz = context;

    set_freq_view = SubGhzSetFreqViewList;

    variable_item_list_set_selected_item(subghz->variable_item_list, 0);
    variable_item_list_reset(subghz->variable_item_list);
    subghz_release_lazy_view(subghz, SubGhzViewIdVariableItemList);

    if(subghz->number_input) {
        number_input_set_result_callback(subghz->number_input, NULL, NULL, 0, 0, 0);
        number_input_set_header_text(subghz->number_input, "");
        subghz_release_lazy_view(subghz, SubGhzViewIdNumberInput);
    }
    if(subghz->popup) {
        popup_reset(subghz->popup);
        subghz_release_lazy_view(subghz, SubGhzViewIdPopup);
    }
}
