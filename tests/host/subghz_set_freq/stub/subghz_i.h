#pragma once

#include <furi.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <applications/main/subghz/helpers/subghz_types.h>
#include <applications/main/subghz/helpers/subghz_custom_event.h>
#include <applications/main/subghz/helpers/subghz_gen_info.h>

typedef enum {
    AlignLeft,
    AlignRight,
    AlignTop,
    AlignBottom,
    AlignCenter,
} Align;

typedef enum {
    SubGhzSceneSetType,
    SubGhzSceneSetFreq,
    SubGhzSceneSetKey,
    SubGhzSceneSetSerial,
    SubGhzSceneSetButton,
    SubGhzSceneSetCounter,
    SubGhzSceneSetSeed,
    SubGhzSceneSaveName,
    SubGhzSceneSaveSuccess,
    SubGhzSceneShowError,
    SubGhzSceneShowErrorSub,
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

typedef struct SubGhzSetting SubGhzSetting;
typedef struct SubGhzTxRx SubGhzTxRx;
typedef struct SceneManager SceneManager;
typedef struct ViewDispatcher ViewDispatcher;
typedef struct Submenu Submenu;
typedef struct VariableItem VariableItem;
typedef struct VariableItemList VariableItemList;
typedef struct NumberInput NumberInput;
typedef struct Popup Popup;

typedef void (*SubmenuItemCallback)(void* context, uint32_t index);
typedef void (*VariableItemChangeCallback)(VariableItem* item);
typedef void (*VariableItemListEnterCallback)(void* context, uint32_t index);
typedef void (*NumberInputCallback)(void* context, int32_t number);
typedef void (*PopupCallback)(void* context);

typedef struct SubGhz {
    SubGhzTxRx* txrx;
    SceneManager* scene_manager;
    ViewDispatcher* view_dispatcher;
    Submenu* submenu;
    Popup* popup;
    NumberInput* number_input;
    VariableItemList* variable_item_list;
    FuriString* error_str;
    GenInfo* gen_info;
} SubGhz;

void view_dispatcher_send_custom_event(ViewDispatcher* vd, uint32_t event);
void view_dispatcher_switch_to_view(ViewDispatcher* vd, uint32_t view_id);

uint32_t scene_manager_get_scene_state(const SceneManager* sm, uint32_t scene_id);
void scene_manager_set_scene_state(SceneManager* sm, uint32_t scene_id, uint32_t state);
void scene_manager_next_scene(SceneManager* sm, uint32_t next_scene);

void submenu_add_item(
    Submenu* submenu,
    const char* label,
    uint32_t index,
    SubmenuItemCallback callback,
    void* context);
void submenu_set_selected_item(Submenu* submenu, uint32_t index);
void submenu_reset(Submenu* submenu);

VariableItemList* subghz_get_variable_item_list(SubGhz* subghz);
NumberInput* subghz_get_number_input(SubGhz* subghz);
Popup* subghz_get_popup(SubGhz* subghz);
void subghz_release_lazy_view(SubGhz* subghz, SubGhzViewId view_id);
#define subghz_switch_to_view(subghz, view_id) \
    view_dispatcher_switch_to_view((subghz)->view_dispatcher, view_id)
void subghz_file_name_clear(SubGhz* subghz);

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
void popup_set_timeout(Popup* popup, uint32_t timeout_in_ms);
void popup_enable_timeout(Popup* popup);
void popup_disable_timeout(Popup* popup);
void popup_reset(Popup* popup);

SubGhzSetting* subghz_txrx_get_setting(SubGhzTxRx* instance);
size_t subghz_setting_get_frequency_count(SubGhzSetting* instance);
uint32_t subghz_setting_get_frequency(SubGhzSetting* instance, size_t idx);
uint32_t subghz_setting_get_frequency_default_index(SubGhzSetting* instance);
size_t subghz_setting_get_preset_count(SubGhzSetting* instance);
const char* subghz_setting_get_preset_name(SubGhzSetting* instance, size_t idx);
uint8_t* subghz_setting_get_preset_data(SubGhzSetting* instance, size_t idx);
size_t subghz_setting_get_preset_data_size(SubGhzSetting* instance, size_t idx);

void subghz_scene_set_type_on_enter(void* context);
bool subghz_scene_set_type_on_event(void* context, SceneManagerEvent event);
void subghz_scene_set_type_on_exit(void* context);

void subghz_scene_set_freq_on_enter(void* context);
bool subghz_scene_set_freq_on_event(void* context, SceneManagerEvent event);
void subghz_scene_set_freq_on_exit(void* context);
