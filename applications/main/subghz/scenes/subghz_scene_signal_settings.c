#include "../subghz_i.h"
#include "subghz/types.h"
#include "../helpers/subghz_custom_event.h"
#include <flipper_format/flipper_format_i.h>
#include <lib/toolbox/value_index.h>
#include <machine/endian.h>
#include <toolbox/strint.h>
#include <lib/subghz/blocks/generic.h>

#define TAG "SubGhzSceneSignalSettings"

enum SignalSettingsIndex {
    SignalSettingsIndexFrequency,
    SignalSettingsIndexModulation,
    SignalSettingsIndexCounterMode,
    SignalSettingsIndexEditCounter,
    SignalSettingsIndexEditButton,
};

typedef enum {
    SignalSettingsViewList,
    SignalSettingsViewByteInput,
    SignalSettingsViewNumberInput,
    SignalSettingsViewPopup,
    SignalSettingsViewSaveErrorPopup,
} SignalSettingsView;

static uint32_t counter_mode = 0xff;
static uint8_t counter_mode_count = 1;
static uint32_t counter32 = 0x0;
static uint16_t counter16 = 0x0;
static uint8_t cnt_byte_count = 0;
static uint8_t* cnt_byte_ptr = NULL;

static FuriString* byte_input_text;

static uint8_t button = 0x0;
static uint8_t btn_byte_count = 1;
static uint8_t* btn_byte_ptr = NULL;

static uint8_t submenu_called = 0;
static SignalSettingsView signal_settings_view = SignalSettingsViewList;
static uint32_t signal_settings_manual_frequency = 0;
static size_t signal_settings_preset_index = 0;
static bool signal_settings_preset_is_custom = false;

#define COUNTER_MODE_COUNT 8
static const char* const counter_mode_text[COUNTER_MODE_COUNT] = {
    "System",
    "Mode 1",
    "Mode 2",
    "Mode 3",
    "Mode 4",
    "Mode 5",
    "Mode 6",
    "Mode 7",
};

static const int32_t counter_mode_value[COUNTER_MODE_COUNT] = {
    0,
    1,
    2,
    3,
    4,
    5,
    6,
    7,
};

typedef struct {
    char* name;
    uint8_t mode_count;
} Protocols;

// List of protocols names and appropriate CounterMode counts
static const Protocols protocols[] = {
    {"Nice FloR-S", 3},
    {"CAME Atomo", 4},
    {"Alutech AT-4N", 3},
    {"KeeLoq", 8},
    {"Phoenix_V2", 3},
};

#define PROTOCOLS_COUNT (sizeof(protocols) / sizeof(Protocols));

static void subghz_scene_signal_settings_format_frequency(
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
    subghz_scene_signal_settings_next_frequency(uint32_t value, SubGhzSetting* setting) {
    uint8_t index = subghz_setting_get_frequency_default_index(setting);
    for(size_t i = 0; i < subghz_setting_get_frequency_count(setting); i++) {
        if(value == subghz_setting_get_frequency(setting, i)) {
            index = i;
            break;
        }
    }
    return index;
}

static void subghz_scene_signal_settings_set_frequency_item(
    VariableItem* item,
    SubGhzSetting* setting,
    uint32_t frequency) {
    char freq_buf[14] = {0};
    subghz_scene_signal_settings_format_frequency(freq_buf, sizeof(freq_buf), frequency);
    variable_item_set_current_value_index(
        item, subghz_scene_signal_settings_next_frequency(frequency, setting));
    variable_item_set_current_value_text(item, freq_buf);
}

static void subghz_scene_signal_settings_save_error_popup_callback(void* context) {
    SubGhz* subghz = context;
    // Runs on the timer thread, so let the scene switch the view
    view_dispatcher_send_custom_event(
        subghz->view_dispatcher, SubGhzCustomEventSignalSettingsSaveErrorDone);
}

static void subghz_scene_signal_settings_show_save_error(SubGhz* subghz) {
    Popup* popup = subghz_get_popup(subghz);
    popup_reset(popup);
    popup_set_header(popup, "Save failed!", 64, 18, AlignCenter, AlignCenter);
    popup_set_text(
        popup,
        "Cannot save signal\n"
        "to SD card",
        64,
        40,
        AlignCenter,
        AlignCenter);
    popup_set_callback(popup, subghz_scene_signal_settings_save_error_popup_callback);
    popup_set_context(popup, subghz);
    popup_set_timeout(popup, 1500);
    popup_enable_timeout(popup);
    signal_settings_view = SignalSettingsViewSaveErrorPopup;
    view_dispatcher_switch_to_view(subghz->view_dispatcher, SubGhzViewIdPopup);
}

static bool
    subghz_scene_signal_settings_update_uint32(SubGhz* subghz, const char* key, uint32_t value) {
    const char* file_path = furi_string_get_cstr(subghz->file_path);
    furi_assert(subghz);
    furi_assert(file_path);

    bool updated = false;
    Storage* storage = furi_record_open(RECORD_STORAGE);
    FlipperFormat* fff_data_file = flipper_format_file_alloc(storage);

    if(flipper_format_file_open_existing(fff_data_file, file_path)) {
        if(flipper_format_insert_or_update_uint32(fff_data_file, key, &value, 1)) {
            FURI_LOG_D(TAG, "Successfully updated %s value %lu", key, value);
            updated = true;
        } else {
            FURI_LOG_E(TAG, "Error update/insert %s value", key);
        }
    } else {
        FURI_LOG_E(TAG, "Error open file %s for writing", file_path);
    }

    flipper_format_file_close(fff_data_file);
    flipper_format_free(fff_data_file);
    furi_record_close(RECORD_STORAGE);

    if(updated) {
        if(subghz_key_load(subghz, file_path, false)) {
            FURI_LOG_D(TAG, "Subghz file was successfully reloaded");
            return true;
        } else {
            FURI_LOG_E(TAG, "Error reloading subghz file");
        }
    }
    return false;
}

static bool subghz_scene_signal_settings_update_frequency(SubGhz* subghz, uint32_t frequency) {
    return subghz_scene_signal_settings_update_uint32(subghz, "Frequency", frequency);
}

static bool subghz_scene_signal_settings_update_preset(
    SubGhz* subghz,
    const char* preset_long,
    const uint8_t* preset_data,
    size_t preset_data_size) {
    const char* file_path = furi_string_get_cstr(subghz->file_path);
    furi_assert(subghz);
    furi_assert(file_path);
    furi_assert(preset_long);

    bool updated = false;
    Storage* storage = furi_record_open(RECORD_STORAGE);
    FlipperFormat* fff_data_file = flipper_format_file_alloc(storage);

    if(flipper_format_file_open_existing(fff_data_file, file_path)) {
        // Remove any previous custom preset fields so switching to or between modulations stays clean
        flipper_format_delete_key(fff_data_file, "Custom_preset_module");
        flipper_format_delete_key(fff_data_file, "Custom_preset_data");
        flipper_format_rewind(fff_data_file);

        if(flipper_format_insert_or_update_string_cstr(fff_data_file, "Preset", preset_long)) {
            updated = true;
            if(!strcmp(preset_long, "FuriHalSubGhzPresetCustom") && preset_data &&
               preset_data_size > 0) {
                FuriString* custom_lines =
                    furi_string_alloc_set_str("Custom_preset_module: CC1101\nCustom_preset_data:");
                for(size_t i = 0; i < preset_data_size; i++) {
                    furi_string_cat_printf(custom_lines, " %02X", preset_data[i]);
                }
                furi_string_cat_str(custom_lines, "\n");
                if(!stream_insert_string(
                       flipper_format_get_raw_stream(fff_data_file), custom_lines)) {
                    FURI_LOG_E(TAG, "Error inserting custom preset fields");
                    updated = false;
                }
                furi_string_free(custom_lines);
            }
        } else {
            FURI_LOG_E(TAG, "Error update/insert Preset value");
        }
    } else {
        FURI_LOG_E(TAG, "Error open file %s for writing", file_path);
    }

    flipper_format_file_close(fff_data_file);
    flipper_format_free(fff_data_file);
    furi_record_close(RECORD_STORAGE);

    if(updated) {
        if(subghz_key_load(subghz, file_path, false)) {
            FURI_LOG_D(TAG, "Subghz file was successfully reloaded");
            return true;
        } else {
            FURI_LOG_E(TAG, "Error reloading subghz file");
        }
    }
    return false;
}

static void subghz_scene_signal_settings_frequency_changed(VariableItem* item) {
    SubGhz* subghz = variable_item_get_context(item);
    uint8_t index = variable_item_get_current_value_index(item);
    SubGhzSetting* setting = subghz_txrx_get_setting(subghz->txrx);
    uint32_t frequency = subghz_setting_get_frequency(setting, index);
    uint32_t prev_frequency = subghz_txrx_get_preset(subghz->txrx).frequency;

    SubGhzTx can_tx = SubGhzTxUnsupported;
    if(subghz_txrx_radio_device_is_frequency_valid(subghz->txrx, frequency)) {
        can_tx = subghz_txrx_radio_device_check_tx(subghz->txrx, frequency);
    }

    if(can_tx != SubGhzTxAllowed) {
        subghz_scene_signal_settings_set_frequency_item(item, setting, prev_frequency);
        subghz_dialog_message_freq_error(subghz, can_tx);
        return;
    }

    if(subghz_scene_signal_settings_update_frequency(subghz, frequency)) {
        char text_buf[14] = {0};
        subghz_scene_signal_settings_format_frequency(text_buf, sizeof(text_buf), frequency);
        variable_item_set_current_value_text(item, text_buf);
    } else {
        subghz_scene_signal_settings_set_frequency_item(item, setting, prev_frequency);
        subghz_scene_signal_settings_show_save_error(subghz);
    }
}

static void subghz_scene_signal_settings_modulation_changed(VariableItem* item) {
    SubGhz* subghz = variable_item_get_context(item);
    uint8_t index = variable_item_get_current_value_index(item);
    SubGhzSetting* setting = subghz_txrx_get_setting(subghz->txrx);

    const char* preset_name = subghz_setting_get_preset_name(setting, index);
    const char* preset_long = subghz_txrx_get_preset_name_long(subghz->txrx, preset_name);
    const uint8_t* preset_data = subghz_setting_get_preset_data(setting, index);
    size_t preset_data_size = subghz_setting_get_preset_data_size(setting, index);

    if(subghz_scene_signal_settings_update_preset(
           subghz, preset_long, preset_data, preset_data_size)) {
        signal_settings_preset_index = index;
        signal_settings_preset_is_custom = false;
        variable_item_set_current_value_text(item, preset_name);
    } else {
        variable_item_set_current_value_index(item, signal_settings_preset_index);
        variable_item_set_current_value_text(
            item,
            signal_settings_preset_is_custom ?
                "Custom" :
                subghz_setting_get_preset_name(setting, signal_settings_preset_index));
        subghz_scene_signal_settings_show_save_error(subghz);
    }
}

void subghz_scene_signal_settings_counter_mode_changed(VariableItem* item) {
    SubGhz* subghz = variable_item_get_context(item);
    uint8_t index = variable_item_get_current_value_index(item);
    uint32_t new_counter_mode = counter_mode_value[index];

    if(subghz_scene_signal_settings_update_uint32(subghz, "CounterMode", new_counter_mode)) {
        counter_mode = new_counter_mode;
        variable_item_set_current_value_text(item, counter_mode_text[index]);
    } else {
        uint8_t prev_index =
            value_index_int32(counter_mode, counter_mode_value, counter_mode_count);
        variable_item_set_current_value_index(item, prev_index);
        variable_item_set_current_value_text(item, counter_mode_text[prev_index]);
        subghz_scene_signal_settings_show_save_error(subghz);
    }
}

void subghz_scene_signal_settings_byte_input_callback(void* context) {
    SubGhz* subghz = context;
    view_dispatcher_send_custom_event(subghz->view_dispatcher, SubGhzCustomEventByteInputDone);
}

static void subghz_scene_signal_settings_number_input_callback(void* context, int32_t number) {
    SubGhz* subghz = context;
    uint32_t frequency = (uint32_t)number * 1000;
    if(!subghz_txrx_radio_device_is_frequency_valid(subghz->txrx, frequency)) {
        view_dispatcher_send_custom_event(
            subghz->view_dispatcher, SubGhzCustomEventNumberInputError);
        return;
    }
    signal_settings_manual_frequency = frequency;
    view_dispatcher_send_custom_event(subghz->view_dispatcher, SubGhzCustomEventNumberInputDone);
}

static void subghz_scene_signal_settings_popup_callback(void* context) {
    SubGhz* subghz = context;
    // Runs on the timer thread, so let the scene switch the view
    view_dispatcher_send_custom_event(subghz->view_dispatcher, SubGhzCustomEventNumberInputRetry);
}

void subghz_scene_signal_settings_variable_item_list_enter_callback(void* context, uint32_t index) {
    SubGhz* subghz = context;

    if(index == SignalSettingsIndexFrequency) {
        SubGhzRadioPreset preset = subghz_txrx_get_preset(subghz->txrx);
        NumberInput* number_input = subghz_get_number_input(subghz);
        number_input_set_header_text(number_input, "Use kHz values, like 433920");
        number_input_set_result_callback(
            number_input,
            subghz_scene_signal_settings_number_input_callback,
            subghz,
            (int32_t)(preset.frequency / 1000),
            100000,
            999999);
        signal_settings_view = SignalSettingsViewNumberInput;
        view_dispatcher_switch_to_view(subghz->view_dispatcher, SubGhzViewIdNumberInput);
    } else if(index == SignalSettingsIndexEditCounter) {
        submenu_called = SignalSettingsIndexEditCounter;
        furi_string_printf(
            byte_input_text,
            "Enter %i-bits counter in HEX",
            subghz_block_generic_global.cnt_length_bit);

        // Setup byte_input view
        ByteInput* byte_input = subghz_get_byte_input(subghz);
        byte_input_set_header_text(byte_input, furi_string_get_cstr(byte_input_text));

        byte_input_set_result_callback(
            byte_input,
            subghz_scene_signal_settings_byte_input_callback,
            NULL,
            subghz,
            cnt_byte_ptr,
            cnt_byte_count);
        signal_settings_view = SignalSettingsViewByteInput;
        view_dispatcher_switch_to_view(subghz->view_dispatcher, SubGhzViewIdByteInput);
    } else if(index == SignalSettingsIndexEditButton) {
        submenu_called = SignalSettingsIndexEditButton;
        furi_string_printf(
            byte_input_text,
            "Enter %i-bits button in HEX",
            subghz_block_generic_global.btn_length_bit);

        // Setup byte_input view
        ByteInput* byte_input = subghz_get_byte_input(subghz);
        byte_input_set_header_text(byte_input, furi_string_get_cstr(byte_input_text));

        byte_input_set_result_callback(
            byte_input,
            subghz_scene_signal_settings_byte_input_callback,
            NULL,
            subghz,
            btn_byte_ptr,
            btn_byte_count);
        signal_settings_view = SignalSettingsViewByteInput;
        view_dispatcher_switch_to_view(subghz->view_dispatcher, SubGhzViewIdByteInput);
    }
}

void subghz_scene_signal_settings_on_enter(void* context) {
    SubGhz* subghz = context;

    // ### Counter mode section ###

    // When we open saved file we do some check and fill up subghz->file_path.
    // So now we use it to check is there CounterMode in file or not
    const char* file_path = furi_string_get_cstr(subghz->file_path);

    furi_assert(subghz);
    furi_assert(file_path);

    signal_settings_view = SignalSettingsViewList;
    cnt_byte_ptr = NULL;
    cnt_byte_count = 0;
    btn_byte_ptr = NULL;

    Storage* storage = furi_record_open(RECORD_STORAGE);
    FlipperFormat* fff_data_file = flipper_format_file_alloc(storage);
    FuriString* tmp_text = furi_string_alloc_set_str("");

    uint32_t tmp_counter_mode = 0;
    counter_mode = 0xff;
    uint8_t mode_count = 1;

    // Open file and check is it contains allowed protocols and CounterMode variable - if not then CounterMode will stay 0xff
    // if file contain allowed protocol but not contain CounterMode value then setup default CounterMode value = 0 and available CounterMode count for this protocol
    // if file contain CounterMode value then load it
    if(!flipper_format_file_open_existing(fff_data_file, file_path)) {
        FURI_LOG_E(TAG, "Error open file %s", file_path);
    } else {
        flipper_format_read_string(fff_data_file, "Protocol", tmp_text);
        // compare available protocols names, load CounterMode value from file and setup variable_item_list values_count
        for(uint8_t i = 0; i < PROTOCOLS_COUNT i++) {
            if(!strcmp(furi_string_get_cstr(tmp_text), protocols[i].name)) {
                mode_count = protocols[i].mode_count;
                if(flipper_format_read_uint32(fff_data_file, "CounterMode", &tmp_counter_mode, 1)) {
                    counter_mode = (uint8_t)tmp_counter_mode;
                } else {
                    counter_mode = 0;
                }
            }
        }
    }
    FURI_LOG_D(TAG, "Loaded CounterMode value %li", counter_mode);

    flipper_format_file_close(fff_data_file);
    flipper_format_free(fff_data_file);
    furi_record_close(RECORD_STORAGE);

    byte_input_text = furi_string_alloc_set_str("Enter ");
    bool counter_not_available = true;
    bool button_not_available = true;

    //Create and Enable/Disable variable_item_list depending on current values
    VariableItemList* variable_item_list = subghz_get_variable_item_list(subghz);
    SubGhzSetting* setting = subghz_txrx_get_setting(subghz->txrx);
    SubGhzRadioPreset preset = subghz_txrx_get_preset(subghz->txrx);
    int32_t value_index;
    VariableItem* item;

    variable_item_list_set_enter_callback(
        variable_item_list,
        subghz_scene_signal_settings_variable_item_list_enter_callback,
        subghz);

    // ### Frequency section ###
    item = variable_item_list_add(
        variable_item_list,
        "Frequency",
        subghz_setting_get_frequency_count(setting),
        subghz_scene_signal_settings_frequency_changed,
        subghz);
    subghz_scene_signal_settings_set_frequency_item(item, setting, preset.frequency);

    // ### Modulation section ###
    size_t preset_count = subghz_setting_get_preset_count(setting);
    const char* current_preset_name = furi_string_get_cstr(preset.name);
    size_t preset_index = 0;
    bool preset_found = false;
    for(size_t i = 0; i < preset_count; i++) {
        if(!strcmp(subghz_setting_get_preset_name(setting, i), current_preset_name)) {
            preset_index = i;
            preset_found = true;
            break;
        }
    }
    signal_settings_preset_index = preset_index;
    signal_settings_preset_is_custom = !preset_found;
    item = variable_item_list_add(
        variable_item_list,
        "Modulation",
        preset_count,
        subghz_scene_signal_settings_modulation_changed,
        subghz);
    variable_item_set_current_value_index(item, preset_index);
    variable_item_set_current_value_text(
        item, preset_found ? subghz_setting_get_preset_name(setting, preset_index) : "Custom");

    // ### Counter mode item ###
    counter_mode_count = mode_count;
    item = variable_item_list_add(
        variable_item_list,
        "Counter Mode",
        mode_count,
        subghz_scene_signal_settings_counter_mode_changed,
        subghz);
    value_index = value_index_int32(counter_mode, counter_mode_value, mode_count);
    variable_item_set_current_value_index(item, value_index);
    variable_item_set_current_value_text(item, counter_mode_text[value_index]);
    variable_item_set_locked(item, (counter_mode == 0xff), "Not available\nfor this\nprotocol !");

    subghz_block_generic_global_reset(NULL);
    SubGhzProtocolDecoderBase* decoder = subghz_txrx_get_decoder(subghz->txrx);

    // deserialize and decode loaded subghz file and push data to subghz_block_generic_global variable
    if(decoder && subghz_get_load_type_file(subghz) != SubGhzLoadTypeFileRaw) {
        if(subghz_protocol_decoder_base_deserialize(
               decoder, subghz_txrx_get_fff_data(subghz->txrx)) == SubGhzProtocolStatusOk) {
            subghz_protocol_decoder_base_get_string(decoder, tmp_text);
        } else {
            FURI_LOG_E(TAG, "Cant deserialize this subghz file");
        }
    }

    // ### Counter edit section ###
    furi_string_reset(tmp_text);
    if(!subghz_block_generic_global.cnt_is_available) {
        counter_mode = 0xff;
        FURI_LOG_D(TAG, "Counter mode and edit not available for this protocol");
    } else {
        counter_not_available = false;

        // Check is there byte_count more than 2 hex bytes long or not
        // To show hex value we must correct revert bytes for ByteInput view with __bswapXX
        if(subghz_block_generic_global.cnt_length_bit > 16) {
            counter32 = subghz_block_generic_global.current_cnt;
            furi_string_printf(tmp_text, "%lX", counter32);
            counter32 = __bswap32(counter32);
            cnt_byte_ptr = (uint8_t*)&counter32;
            cnt_byte_count = 4;
        } else {
            counter16 = subghz_block_generic_global.current_cnt;
            furi_string_printf(tmp_text, "%X", counter16);
            counter16 = __bswap16(counter16);
            cnt_byte_ptr = (uint8_t*)&counter16;
            cnt_byte_count = 2;
        }
    }

    item = variable_item_list_add(variable_item_list, "Edit Counter", 1, NULL, subghz);
    variable_item_set_current_value_index(item, 0);
    variable_item_set_current_value_text(item, furi_string_get_cstr(tmp_text));
    variable_item_set_locked(item, (counter_not_available), "Not available\nfor this\nprotocol !");

    // ### Button edit section ###
    furi_string_reset(tmp_text);
    if(!subghz_block_generic_global.btn_is_available) {
        FURI_LOG_D(TAG, "Button edit not available for this protocol");
    } else {
        button_not_available = false;
        button = subghz_block_generic_global.current_btn;
        furi_string_printf(tmp_text, "%X", button);
        btn_byte_ptr = (uint8_t*)&button;
    }

    item = variable_item_list_add(variable_item_list, "Edit Button", 1, NULL, subghz);
    variable_item_set_current_value_index(item, 0);
    variable_item_set_current_value_text(item, furi_string_get_cstr(tmp_text));
    variable_item_set_locked(item, (button_not_available), "Not available\nfor this\nprotocol !");

    if(!counter_not_available) {
        furi_assert(cnt_byte_ptr);
        furi_assert(cnt_byte_count > 0);
    }
    if(!button_not_available) {
        furi_assert(btn_byte_ptr);
    }

    furi_string_free(tmp_text);

    view_dispatcher_switch_to_view(subghz->view_dispatcher, SubGhzViewIdVariableItemList);
}

bool subghz_scene_signal_settings_on_event(void* context, SceneManagerEvent event) {
    SubGhz* subghz = context;

    if(event.type == SceneManagerEventTypeCustom) {
        if(event.event == SubGhzCustomEventByteInputDone) {
            switch(submenu_called) {
            // edit counter
            case SignalSettingsIndexEditCounter:
                switch(cnt_byte_count) {
                case 2:
                    // set new cnt value and override_flag to global variable and call transmit to generate and save subghz signal
                    counter16 = __bswap16(counter16);
                    subghz_block_generic_global_counter_override_set(counter16);
                    subghz_tx_start(subghz, subghz_txrx_get_fff_data(subghz->txrx));
                    subghz_txrx_stop(subghz->txrx);
                    break;
                case 4:
                    // the same for 32 bit Counter
                    counter32 = __bswap32(counter32);
                    subghz_block_generic_global_counter_override_set(counter32);
                    subghz_tx_start(subghz, subghz_txrx_get_fff_data(subghz->txrx));
                    subghz_txrx_stop(subghz->txrx);
                    break;
                default:
                    break;
                }
                break;
            // edit button
            case SignalSettingsIndexEditButton: {
                subghz_block_generic_global_button_override_set(button);
                // save counter mult to rewrite subghz signal without changing counter
                int32_t tmp_counter = furi_hal_subghz_get_rolling_counter_mult();
                furi_hal_subghz_set_rolling_counter_mult(0);
                if(subghz_tx_start(subghz, subghz_txrx_get_fff_data(subghz->txrx))) {
                    subghz_txrx_stop(subghz->txrx);
                    subghz_save_to_file(subghz);
                }
                // restore counter mult
                furi_hal_subghz_set_rolling_counter_mult(tmp_counter);
                break;
            }
            default:
                break;
            }

            signal_settings_view = SignalSettingsViewList;
            scene_manager_previous_scene(subghz->scene_manager);
            return true;
        } else if(event.event == SubGhzCustomEventNumberInputDone) {
            uint32_t frequency = signal_settings_manual_frequency;
            SubGhzTx can_tx = subghz_txrx_radio_device_check_tx(subghz->txrx, frequency);
            if(can_tx != SubGhzTxAllowed) {
                subghz_dialog_message_freq_error(subghz, can_tx);
                return true;
            }
            SubGhzSetting* setting = subghz_txrx_get_setting(subghz->txrx);
            VariableItem* freq_item =
                variable_item_list_get(subghz->variable_item_list, SignalSettingsIndexFrequency);
            uint32_t prev_frequency = subghz_txrx_get_preset(subghz->txrx).frequency;
            if(subghz_scene_signal_settings_update_frequency(subghz, frequency)) {
                subghz_scene_signal_settings_set_frequency_item(freq_item, setting, frequency);
                signal_settings_view = SignalSettingsViewList;
                view_dispatcher_switch_to_view(
                    subghz->view_dispatcher, SubGhzViewIdVariableItemList);
            } else {
                subghz_scene_signal_settings_set_frequency_item(
                    freq_item, setting, prev_frequency);
                subghz_scene_signal_settings_show_save_error(subghz);
            }
            return true;
        } else if(event.event == SubGhzCustomEventNumberInputError) {
            Popup* popup = subghz_get_popup(subghz);
            popup_reset(popup);
            popup_set_header(popup, "Invalid frequency!", 64, 18, AlignCenter, AlignCenter);
            popup_set_text(
                popup,
                "Must be 281-361,\n"
                "378-481, 749-962 MHz",
                64,
                40,
                AlignCenter,
                AlignCenter);
            popup_set_callback(popup, subghz_scene_signal_settings_popup_callback);
            popup_set_context(popup, subghz);
            popup_set_timeout(popup, 1500);
            popup_enable_timeout(popup);
            signal_settings_view = SignalSettingsViewPopup;
            view_dispatcher_switch_to_view(subghz->view_dispatcher, SubGhzViewIdPopup);
            return true;
        } else if(event.event == SubGhzCustomEventNumberInputRetry) {
            // Back may have closed the popup before this event arrived
            if(signal_settings_view == SignalSettingsViewPopup) {
                signal_settings_view = SignalSettingsViewNumberInput;
                view_dispatcher_switch_to_view(subghz->view_dispatcher, SubGhzViewIdNumberInput);
            }
            return true;
        } else if(event.event == SubGhzCustomEventSignalSettingsSaveErrorDone) {
            // Back may have closed the popup before this event arrived
            if(signal_settings_view == SignalSettingsViewSaveErrorPopup) {
                signal_settings_view = SignalSettingsViewList;
                view_dispatcher_switch_to_view(
                    subghz->view_dispatcher, SubGhzViewIdVariableItemList);
            }
            return true;
        }
    } else if(event.type == SceneManagerEventTypeBack) {
        if(signal_settings_view == SignalSettingsViewPopup) {
            signal_settings_view = SignalSettingsViewNumberInput;
            view_dispatcher_switch_to_view(subghz->view_dispatcher, SubGhzViewIdNumberInput);
            return true;
        } else if(
            signal_settings_view == SignalSettingsViewSaveErrorPopup ||
            signal_settings_view == SignalSettingsViewNumberInput ||
            signal_settings_view == SignalSettingsViewByteInput) {
            signal_settings_view = SignalSettingsViewList;
            view_dispatcher_switch_to_view(subghz->view_dispatcher, SubGhzViewIdVariableItemList);
            return true;
        }
    }
    return false;
}

void subghz_scene_signal_settings_on_exit(void* context) {
    SubGhz* subghz = context;

    furi_assert(subghz);

    signal_settings_view = SignalSettingsViewList;

    // Clear views
    variable_item_list_set_selected_item(subghz->variable_item_list, 0);
    variable_item_list_reset(subghz->variable_item_list);
    subghz_release_lazy_view(subghz, SubGhzViewIdVariableItemList);
    if(subghz->byte_input) {
        byte_input_set_result_callback(subghz->byte_input, NULL, NULL, NULL, NULL, 0);
        byte_input_set_header_text(subghz->byte_input, "");
        subghz_release_lazy_view(subghz, SubGhzViewIdByteInput);
    }
    if(subghz->number_input) {
        number_input_set_result_callback(subghz->number_input, NULL, NULL, 0, 0, 0);
        number_input_set_header_text(subghz->number_input, "");
        subghz_release_lazy_view(subghz, SubGhzViewIdNumberInput);
    }
    if(subghz->popup) {
        popup_reset(subghz->popup);
        subghz_release_lazy_view(subghz, SubGhzViewIdPopup);
    }
    furi_string_free(byte_input_text);
}
