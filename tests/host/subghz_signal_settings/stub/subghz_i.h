#pragma once

#include <furi.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <storage/storage.h>
#include <flipper_format/flipper_format.h>
#include <flipper_format/flipper_format_i.h>
#include <applications/main/subghz/helpers/subghz_types.h>
#include <applications/main/subghz/helpers/subghz_custom_event.h>

#ifndef SET_BIT
#define SET_BIT(REG, BIT)   ((REG) |= (BIT))
#define CLEAR_BIT(REG, BIT) ((REG) &= ~(BIT))
#define READ_BIT(REG, BIT)  ((REG) & (BIT))
#endif

typedef enum {
    FuriHalRtcFlagDebug = 1 << 0,
} FuriHalRtcFlag;

typedef enum {
    SubGhzTxAllowed,
    SubGhzTxBlockedRegionNotProvisioned,
    SubGhzTxBlockedRegion,
    SubGhzTxBlockedDefault,
    SubGhzTxUnsupported,
} SubGhzTx;

typedef enum {
    AlignLeft,
    AlignRight,
    AlignTop,
    AlignBottom,
    AlignCenter,
} Align;

typedef enum {
    SubGhzProtocolFlag_Decodable = 1 << 0,
    SubGhzProtocolFlag_BinRAW = 1 << 1,
} SubGhzProtocolFlag;

typedef enum {
    SubGhzProtocolFilter_ReversRB2 = 1 << 0,
    SubGhzProtocolFilter_Alarms = 1 << 1,
    SubGhzProtocolFilter_Sensors = 1 << 2,
    SubGhzProtocolFilter_Princeton = 1 << 3,
    SubGhzProtocolFilter_NiceFlorS = 1 << 4,
} SubGhzProtocolFilter;

typedef enum {
    SubGhzProtocolStatusOk,
    SubGhzProtocolStatusError,
} SubGhzProtocolStatus;

typedef enum {
    SubGhzSceneReadRAW,
    SubGhzSceneReceiverConfig,
    SubGhzSceneNeedSaving,
    SubGhzScenePlugins,
    SubGhzSceneSignalSettings,
    SubGhzSceneSavedMenu,
    SubGhzSceneTransmitter,
    SubGhzSceneDelete,
    SubGhzSceneCompare,
    SubGhzSceneSaveName,
    SubGhzSceneShowGps,
    SubGhzSceneNum,
} SubGhzScene;

typedef enum {
    SceneManagerEventTypeCustom,
    SceneManagerEventTypeBack,
    SceneManagerEventTypeTick,
} SceneManagerEventType;

typedef struct {
    SceneManagerEventType type;
    uint32_t event;
} SceneManagerEvent;

typedef struct {
    FuriString* name;
    uint32_t frequency;
    float latitude;
    float longitude;
    uint8_t* data;
    size_t data_size;
} SubGhzRadioPreset;

typedef struct SubGhzSetting SubGhzSetting;
typedef struct SubGhzTxRx SubGhzTxRx;
typedef struct SubGhzHistory SubGhzHistory;
typedef struct SubGhzThresholdRssi SubGhzThresholdRssi;
typedef struct SubGhzProtocolDecoderBase SubGhzProtocolDecoderBase;
typedef struct SceneManager SceneManager;
typedef struct ViewDispatcher ViewDispatcher;
typedef struct VariableItem VariableItem;
typedef struct VariableItemList VariableItemList;
typedef struct ByteInput ByteInput;
typedef struct NumberInput NumberInput;
typedef struct Popup Popup;
typedef struct Submenu Submenu;

typedef void (*VariableItemChangeCallback)(VariableItem* item);
typedef void (*VariableItemListEnterCallback)(void* context, uint32_t index);
typedef void (*ByteInputCallback)(void* context);
typedef void (*NumberInputCallback)(void* context, int32_t number);
typedef void (*PopupCallback)(void* context);
typedef void (*SubmenuItemCallback)(void* context, uint32_t index);

#define SUBGHZ_LAST_SETTING_DEFAULT_FREQUENCY 433920000
#define SUBGHZ_LAST_SETTING_DEFAULT_PRESET    1

typedef struct {
    uint32_t frequency;
    uint32_t preset_index;
    bool enable_hopping;
    uint32_t ignore_filter;
    uint32_t filter;
    float rssi;
    bool delete_old_signals;
    bool remove_duplicates;
    uint32_t repeater_state;
    bool enable_sound;
    bool autosave;
    float hopping_threshold;
    uint8_t tx_power;
} SubGhzLastSettings;

typedef struct SubGhz {
    SubGhzTxRx* txrx;
    SceneManager* scene_manager;
    ViewDispatcher* view_dispatcher;
    Submenu* submenu;
    Popup* popup;
    ByteInput* byte_input;
    NumberInput* number_input;
    VariableItemList* variable_item_list;
    FuriString* file_path;
    SubGhzLastSettings* last_settings;
    SubGhzProtocolFlag filter;
    SubGhzProtocolFilter ignore_filter;
    bool remove_duplicates;
    SubGhzThresholdRssi* threshold_rssi;
    SubGhzHistory* history;
    void* gps;
    SubGhzRepeaterState repeater;
    bool repeater_bin_raw_was_off;
    SubGhzLoadTypeFile load_type_file;
    uint8_t tx_power;
} SubGhz;

// Stub APIs implemented in test_subghz_signal_settings.c
bool furi_hal_rtc_is_flag_set(FuriHalRtcFlag flag);
int32_t furi_hal_subghz_get_rolling_counter_mult(void);
void furi_hal_subghz_set_rolling_counter_mult(int32_t mult);

void view_dispatcher_send_custom_event(ViewDispatcher* vd, uint32_t event);
void view_dispatcher_switch_to_view(ViewDispatcher* vd, uint32_t view_id);

uint32_t scene_manager_get_scene_state(const SceneManager* sm, uint32_t scene_id);
void scene_manager_set_scene_state(SceneManager* sm, uint32_t scene_id, uint32_t state);
void scene_manager_next_scene(SceneManager* sm, uint32_t next_scene);
bool scene_manager_previous_scene(SceneManager* sm);

VariableItemList* subghz_get_variable_item_list(SubGhz* subghz);
ByteInput* subghz_get_byte_input(SubGhz* subghz);
NumberInput* subghz_get_number_input(SubGhz* subghz);
Popup* subghz_get_popup(SubGhz* subghz);
void subghz_release_lazy_view(SubGhz* subghz, SubGhzViewId view_id);
#define subghz_switch_to_view(subghz, view_id) \
    view_dispatcher_switch_to_view((subghz)->view_dispatcher, view_id)

VariableItem* variable_item_list_add(
    VariableItemList* list,
    const char* label,
    uint8_t values_count,
    VariableItemChangeCallback change_cb,
    void* context);
VariableItem* variable_item_list_get(VariableItemList* list, uint8_t position);
void variable_item_list_set_enter_callback(
    VariableItemList* list,
    VariableItemListEnterCallback cb,
    void* context);
void variable_item_list_set_selected_item(VariableItemList* list, uint8_t index);
void variable_item_list_reset(VariableItemList* list);
void* variable_item_get_context(VariableItem* item);
uint8_t variable_item_get_current_value_index(VariableItem* item);
void variable_item_set_current_value_index(VariableItem* item, uint8_t index);
void variable_item_set_current_value_text(VariableItem* item, const char* text);
void variable_item_set_item_label(VariableItem* item, const char* label);
void variable_item_set_locked(VariableItem* item, bool locked, const char* msg);

void byte_input_set_header_text(ByteInput* bi, const char* text);
void byte_input_set_result_callback(
    ByteInput* bi,
    ByteInputCallback input_cb,
    void* changed_cb,
    void* context,
    uint8_t* bytes,
    uint8_t bytes_count);

void number_input_set_header_text(NumberInput* ni, const char* text);
void number_input_set_result_callback(
    NumberInput* ni,
    NumberInputCallback input_cb,
    void* context,
    int32_t current_number,
    int32_t min_value,
    int32_t max_value);

void popup_set_header(
    Popup* popup,
    const char* text,
    uint8_t x,
    uint8_t y,
    Align horizontal,
    Align vertical);
void popup_set_text(
    Popup* popup,
    const char* text,
    uint8_t x,
    uint8_t y,
    Align horizontal,
    Align vertical);
void popup_set_callback(Popup* popup, PopupCallback callback);
void popup_set_context(Popup* popup, void* context);
void popup_set_timeout(Popup* popup, uint32_t timeout_ms);
void popup_enable_timeout(Popup* popup);
void popup_reset(Popup* popup);

void submenu_add_item(
    Submenu* submenu,
    const char* label,
    uint32_t index,
    SubmenuItemCallback callback,
    void* callback_context);
void submenu_add_lockable_item(
    Submenu* submenu,
    const char* label,
    uint32_t index,
    SubmenuItemCallback callback,
    void* callback_context,
    bool locked,
    const char* locked_message);
void submenu_set_selected_item(Submenu* submenu, uint32_t index);
void submenu_reset(Submenu* submenu);

float subghz_txrx_get_latitude(SubGhzTxRx* txrx);
float subghz_txrx_get_longitude(SubGhzTxRx* txrx);

// SubGhzSetting stubs
size_t subghz_setting_get_frequency_count(SubGhzSetting* setting);
uint32_t subghz_setting_get_frequency(SubGhzSetting* setting, size_t idx);
uint32_t subghz_setting_get_frequency_default_index(SubGhzSetting* setting);
uint32_t subghz_setting_get_default_frequency(SubGhzSetting* setting);
void subghz_setting_set_default_frequency(SubGhzSetting* setting, uint32_t freq);
size_t subghz_setting_get_preset_count(SubGhzSetting* setting);
const char* subghz_setting_get_preset_name(SubGhzSetting* setting, size_t idx);
int subghz_setting_get_inx_preset_by_name(SubGhzSetting* setting, const char* name);
uint8_t* subghz_setting_get_preset_data(SubGhzSetting* setting, size_t idx);
size_t subghz_setting_get_preset_data_size(SubGhzSetting* setting, size_t idx);

// SubGhzTxRx & app stubs
SubGhzSetting* subghz_txrx_get_setting(SubGhzTxRx* txrx);
SubGhzRadioPreset subghz_txrx_get_preset(SubGhzTxRx* txrx);
void subghz_txrx_set_preset(
    SubGhzTxRx* txrx,
    const char* preset_name,
    uint32_t frequency,
    float lat,
    float lon,
    uint8_t* data,
    size_t data_size);
const char* subghz_txrx_set_preset_internal(
    SubGhzTxRx* txrx,
    uint32_t frequency,
    uint8_t index,
    uint8_t tx_power);
uint8_t* subghz_txrx_set_tx_power(uint8_t* data, size_t data_size, uint8_t tx_power);
const char* subghz_txrx_get_preset_name(SubGhzTxRx* txrx, const char* preset);
const char* subghz_txrx_get_preset_name_long(SubGhzTxRx* txrx, const char* preset_name);
SubGhzHopperState subghz_txrx_hopper_get_state(SubGhzTxRx* txrx);
void subghz_txrx_hopper_set_state(SubGhzTxRx* txrx, SubGhzHopperState state);
SubGhzSpeakerState subghz_txrx_speaker_get_state(SubGhzTxRx* txrx);
void subghz_txrx_speaker_set_state(SubGhzTxRx* txrx, SubGhzSpeakerState state);
void subghz_txrx_receiver_set_filter(SubGhzTxRx* txrx, SubGhzProtocolFlag filter);
void subghz_txrx_receiver_set_ignore_filter(SubGhzTxRx* txrx, SubGhzProtocolFilter filter);
bool subghz_txrx_radio_device_is_frequency_valid(SubGhzTxRx* txrx, uint32_t frequency);
SubGhzTx subghz_txrx_radio_device_check_tx(SubGhzTxRx* txrx, uint32_t frequency);
void subghz_txrx_plugins_get_summary(SubGhzTxRx* txrx, char* text, size_t size);
SubGhzProtocolDecoderBase* subghz_txrx_get_decoder(SubGhzTxRx* txrx);
FlipperFormat* subghz_txrx_get_fff_data(SubGhzTxRx* txrx);
void subghz_txrx_stop(SubGhzTxRx* txrx);

SubGhzProtocolStatus subghz_protocol_decoder_base_deserialize(
    SubGhzProtocolDecoderBase* decoder,
    FlipperFormat* fff);
void subghz_protocol_decoder_base_get_string(
    SubGhzProtocolDecoderBase* decoder,
    FuriString* output);

void subghz_threshold_rssi_set(SubGhzThresholdRssi* rssi, float val);
float subghz_threshold_rssi_get(SubGhzThresholdRssi* rssi);
uint16_t subghz_history_get_last_index(SubGhzHistory* history);
void subghz_history_remove_duplicates(SubGhzHistory* history);
bool subghz_last_settings_save(SubGhzLastSettings* settings);
void subghz_rx_key_state_set(SubGhz* subghz, SubGhzRxKeyState state);
void subghz_lock(SubGhz* subghz);
bool subghz_key_load(SubGhz* subghz, const char* file_path, bool show_dialog);
bool subghz_tx_start(SubGhz* subghz, FlipperFormat* flipper_format);
void subghz_save_to_file(void* context);
void subghz_dialog_message_freq_error(SubGhz* subghz, SubGhzTx can_tx);
SubGhzLoadTypeFile subghz_get_load_type_file(SubGhz* subghz);
