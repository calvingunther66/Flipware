/* Abandon hope, all ye who enter here. */

#include <furi/core/log.h>
#include <subghz/types.h>
#include <lib/toolbox/path.h>
#include <float_tools.h>
#include "subghz_i.h"
#include <applications/main/archive/helpers/archive_helpers_ext.h>
#include <momentum/momentum.h>

#include "scenes/subghz_scene_start.h"

#include "subghz_fap.h"

#define TAG "SubGhzApp"

bool subghz_custom_event_callback(void* context, uint32_t event) {
    furi_assert(context);
    SubGhz* subghz = context;
    return scene_manager_handle_custom_event(subghz->scene_manager, event);
}

bool subghz_back_event_callback(void* context) {
    furi_assert(context);
    SubGhz* subghz = context;
    return scene_manager_handle_back_event(subghz->scene_manager);
}

void subghz_tick_event_callback(void* context) {
    furi_assert(context);
    SubGhz* subghz = context;
    scene_manager_handle_tick_event(subghz->scene_manager);
}

static void subghz_rpc_command_callback(const RpcAppSystemEvent* event, void* context) {
    furi_assert(context);
    SubGhz* subghz = context;

    furi_assert(subghz->rpc_ctx);

    if(event->type == RpcAppEventTypeSessionClose) {
        view_dispatcher_send_custom_event(
            subghz->view_dispatcher, SubGhzCustomEventSceneRpcSessionClose);
        rpc_system_app_set_callback(subghz->rpc_ctx, NULL, NULL);
        subghz->rpc_ctx = NULL;
    } else if(event->type == RpcAppEventTypeAppExit) {
        view_dispatcher_send_custom_event(subghz->view_dispatcher, SubGhzCustomEventSceneExit);
    } else if(event->type == RpcAppEventTypeLoadFile) {
        furi_assert(event->data.type == RpcAppSystemEventDataTypeString);
        furi_string_set(subghz->file_path, event->data.string);
        view_dispatcher_send_custom_event(subghz->view_dispatcher, SubGhzCustomEventSceneRpcLoad);
    } else if(event->type == RpcAppEventTypeButtonPress) {
        view_dispatcher_send_custom_event(
            subghz->view_dispatcher, SubGhzCustomEventSceneRpcButtonPress);
    } else if(event->type == RpcAppEventTypeButtonRelease) {
        view_dispatcher_send_custom_event(
            subghz->view_dispatcher, SubGhzCustomEventSceneRpcButtonRelease);
    } else if(event->type == RpcAppEventTypeButtonPressRelease) {
        view_dispatcher_send_custom_event(
            subghz->view_dispatcher, SubGhzCustomEventSceneRpcButtonPressRelease);
    } else {
        rpc_system_app_confirm(subghz->rpc_ctx, false);
    }
}

static void subghz_load_custom_presets(SubGhzSetting* setting) {
    furi_assert(setting);

    static const char* presets[][2] = {
        // FM95
        {"FM95",
         "02 0D 0B 06 08 32 07 04 14 00 13 02 12 04 11 83 10 67 15 24 18 18 19 16 1D 91 1C 00 1B 07 20 FB 22 10 21 56 00 00 C0 00 00 00 00 00 00 00"},

        // #2-FSK 200khz BW / 135kHz Filter/ 15.86Khz Deviation + Ramping
        {"FM15k",
         "02 0D 03 47 08 32 0B 06 15 32 14 00 13 00 12 00 11 32 10 A7 18 18 19 1D 1D 92 1C 00 1B 04 20 FB 22 17 21 B6 00 00 00 12 0E 34 60 C5 C1 C0"},

        // Pagers
        {"Pagers",
         "02 0D 07 04 08 32 0B 06 10 64 11 93 12 0C 13 02 14 00 15 15 18 18 19 16 1B 07 1C 00 1D 91 20 FB 21 56 22 10 00 00 C0 00 00 00 00 00 00 00"},
    };

    FlipperFormat* fff_temp = flipper_format_string_alloc();

    for(size_t i = 0; i < COUNT_OF(presets); i++) {
        flipper_format_insert_or_update_string_cstr(fff_temp, "Custom_preset_data", presets[i][1]);

        flipper_format_rewind(fff_temp);
        subghz_setting_load_custom_preset(setting, presets[i][0], fff_temp);
    }

    flipper_format_free(fff_temp);

#ifdef FURI_DEBUG
    subghz_setting_customs_presets_to_log(setting);
#endif
}

#define SUBGHZ_LAZY_VIEW_GETTER(fn_name, RetType, field, view_id, alloc_call, get_view_call) \
    RetType* fn_name(SubGhz* subghz) {                                                       \
        furi_assert(subghz);                                                                 \
        subghz->views_to_release &= ~(1UL << (view_id));                                     \
        if(!subghz->field) {                                                                 \
            subghz->field = (alloc_call);                                                    \
            view_dispatcher_add_view(                                                        \
                subghz->view_dispatcher, (view_id), get_view_call(subghz->field));           \
        }                                                                                    \
        return subghz->field;                                                                \
    }

#define SUBGHZ_RELEASE_CASE(view_id, field, free_call)                \
    case(view_id):                                                    \
        if(subghz->field) {                                           \
            view_dispatcher_remove_view(subghz->view_dispatcher, id); \
            free_call(subghz->field);                                 \
            subghz->field = NULL;                                     \
        }                                                             \
        break

SUBGHZ_LAZY_VIEW_GETTER(
    subghz_get_popup,
    Popup,
    popup,
    SubGhzViewIdPopup,
    popup_alloc(),
    popup_get_view)
SUBGHZ_LAZY_VIEW_GETTER(
    subghz_get_text_input,
    TextInput,
    text_input,
    SubGhzViewIdTextInput,
    text_input_alloc(),
    text_input_get_view)
SUBGHZ_LAZY_VIEW_GETTER(
    subghz_get_byte_input,
    ByteInput,
    byte_input,
    SubGhzViewIdByteInput,
    byte_input_alloc(),
    byte_input_get_view)
SUBGHZ_LAZY_VIEW_GETTER(
    subghz_get_number_input,
    NumberInput,
    number_input,
    SubGhzViewIdNumberInput,
    number_input_alloc(),
    number_input_get_view)
SUBGHZ_LAZY_VIEW_GETTER(
    subghz_get_widget,
    Widget,
    widget,
    SubGhzViewIdWidget,
    widget_alloc(),
    widget_get_view)
SUBGHZ_LAZY_VIEW_GETTER(
    subghz_get_variable_item_list,
    VariableItemList,
    variable_item_list,
    SubGhzViewIdVariableItemList,
    variable_item_list_alloc(),
    variable_item_list_get_view)
#ifndef SUBGHZ_ADD_MANUALLY
SUBGHZ_LAZY_VIEW_GETTER(
    subghz_get_receiver,
    SubGhzViewReceiver,
    subghz_receiver,
    SubGhzViewIdReceiver,
    subghz_view_receiver_alloc(),
    subghz_view_receiver_get_view)
SUBGHZ_LAZY_VIEW_GETTER(
    subghz_get_receiver_info,
    SubGhzViewReceiverInfo,
    subghz_receiver_info,
    SubGhzViewIdReceiverInfo,
    subghz_view_receiver_info_alloc(),
    subghz_view_receiver_info_get_view)
SUBGHZ_LAZY_VIEW_GETTER(
    subghz_get_transmitter,
    SubGhzViewTransmitter,
    subghz_transmitter,
    SubGhzViewIdTransmitter,
    subghz_view_transmitter_alloc(),
    subghz_view_transmitter_get_view)
SUBGHZ_LAZY_VIEW_GETTER(
    subghz_get_frequency_analyzer,
    SubGhzFrequencyAnalyzer,
    subghz_frequency_analyzer,
    SubGhzViewIdFrequencyAnalyzer,
    subghz_frequency_analyzer_alloc(subghz->txrx),
    subghz_frequency_analyzer_get_view)
SUBGHZ_LAZY_VIEW_GETTER(
    subghz_get_read_raw,
    SubGhzReadRAW,
    subghz_read_raw,
    SubGhzViewIdReadRAW,
    subghz_read_raw_alloc(subghz->raw_send_only),
    subghz_read_raw_get_view)
#endif

static void subghz_free_lazy_view(SubGhz* subghz, SubGhzViewId view_id) {
    SubGhzViewId id = view_id;
    switch(view_id) {
        SUBGHZ_RELEASE_CASE(SubGhzViewIdPopup, popup, popup_free);
        SUBGHZ_RELEASE_CASE(SubGhzViewIdTextInput, text_input, text_input_free);
        SUBGHZ_RELEASE_CASE(SubGhzViewIdByteInput, byte_input, byte_input_free);
        SUBGHZ_RELEASE_CASE(SubGhzViewIdNumberInput, number_input, number_input_free);
        SUBGHZ_RELEASE_CASE(SubGhzViewIdWidget, widget, widget_free);
        SUBGHZ_RELEASE_CASE(
            SubGhzViewIdVariableItemList, variable_item_list, variable_item_list_free);
#ifndef SUBGHZ_ADD_MANUALLY
        SUBGHZ_RELEASE_CASE(SubGhzViewIdReceiver, subghz_receiver, subghz_view_receiver_free);
        SUBGHZ_RELEASE_CASE(
            SubGhzViewIdReceiverInfo, subghz_receiver_info, subghz_view_receiver_info_free);
        SUBGHZ_RELEASE_CASE(
            SubGhzViewIdTransmitter, subghz_transmitter, subghz_view_transmitter_free);
        SUBGHZ_RELEASE_CASE(
            SubGhzViewIdFrequencyAnalyzer,
            subghz_frequency_analyzer,
            subghz_frequency_analyzer_free);
        SUBGHZ_RELEASE_CASE(SubGhzViewIdReadRAW, subghz_read_raw, subghz_read_raw_free);
        SUBGHZ_RELEASE_CASE(SubGhzViewIdCompare, subghz_compare, subghz_view_compare_free);
#endif
    default:
        break;
    }
}

void subghz_release_lazy_view(SubGhz* subghz, SubGhzViewId view_id) {
    furi_assert(subghz);
    if(view_id == subghz->current_view) {
        // Removing the view on screen stops the view dispatcher, which closes the app. A scene's
        // on_exit runs before the next scene shows its view, so this one is freed after that.
        subghz->views_to_release |= 1UL << view_id;
    } else {
        subghz_free_lazy_view(subghz, view_id);
    }
}

void subghz_switch_to_view(SubGhz* subghz, SubGhzViewId view_id) {
    furi_assert(subghz);
    view_dispatcher_switch_to_view(subghz->view_dispatcher, view_id);
    subghz->current_view = view_id;

    uint32_t to_release = subghz->views_to_release & ~(1UL << view_id);
    subghz->views_to_release = 0;
    for(uint32_t i = 0; to_release; i++, to_release >>= 1) {
        if(to_release & 1UL) subghz_free_lazy_view(subghz, i);
    }
}

SubGhz* subghz_alloc(bool alloc_for_tx_only) {
    SubGhz* subghz = calloc(1, sizeof(SubGhz));
    subghz->raw_send_only = alloc_for_tx_only;

    subghz->file_path = furi_string_alloc();
    subghz->file_path_tmp = furi_string_alloc();

    // GUI
    subghz->gui = furi_record_open(RECORD_GUI);

    // View Dispatcher
    subghz->view_dispatcher = view_dispatcher_alloc();

    subghz->scene_manager = scene_manager_alloc(&subghz_scene_handlers, subghz);
    view_dispatcher_set_event_callback_context(subghz->view_dispatcher, subghz);
    view_dispatcher_set_custom_event_callback(
        subghz->view_dispatcher, subghz_custom_event_callback);
    view_dispatcher_set_navigation_event_callback(
        subghz->view_dispatcher, subghz_back_event_callback);
    view_dispatcher_set_tick_event_callback(
        subghz->view_dispatcher, subghz_tick_event_callback, 100);

    // Open Notification record
    subghz->notifications = furi_record_open(RECORD_NOTIFICATION);
#if SUBGHZ_MEASURE_LOADING
    uint32_t load_ticks = furi_get_tick();
#endif
    subghz->txrx = subghz_txrx_alloc();

    if(!alloc_for_tx_only) {
        // SubMenu (lightweight root menu; heavy views are allocated lazily on scene enter)
        subghz->submenu = submenu_alloc();
        view_dispatcher_add_view(
            subghz->view_dispatcher, SubGhzViewIdMenu, submenu_get_view(subghz->submenu));
    }
    //Dialog
    subghz->dialogs = furi_record_open(RECORD_DIALOGS);

#ifndef SUBGHZ_ADD_MANUALLY
    //init threshold rssi
    subghz->threshold_rssi = subghz_threshold_rssi_alloc();

    //init TxRx & Protocol & History & KeyBoard
    subghz_unlock(subghz);

    SubGhzSetting* setting = subghz_txrx_get_setting(subghz->txrx);

    subghz_load_custom_presets(setting);

    // Load last used values for Read, Read RAW, etc. or default
    subghz->last_settings = subghz_last_settings_alloc();
    size_t preset_count = subghz_setting_get_preset_count(setting);
    subghz_last_settings_load(subghz->last_settings, preset_count);
    if(!alloc_for_tx_only) {
        // Keep a saved frequency if the active radio supports it; otherwise fall back to a setting preset
        uint32_t last_frequency = subghz->last_settings->frequency;
        if(!subghz_txrx_radio_device_is_frequency_valid(subghz->txrx, last_frequency)) {
            size_t count = subghz_setting_get_frequency_count(setting);
            bool found_default = false;
            for(size_t i = 0; i < count; i++) {
                if(subghz_setting_get_frequency(setting, i) ==
                   SUBGHZ_LAST_SETTING_DEFAULT_FREQUENCY) {
                    found_default = true;
                    break;
                }
            }
            if(found_default) {
                last_frequency = SUBGHZ_LAST_SETTING_DEFAULT_FREQUENCY;
            } else if(count > 0) {
                last_frequency = subghz_setting_get_frequency(setting, 0);
            }
            subghz->last_settings->frequency = last_frequency;
        }

        subghz_txrx_set_preset_internal(
            subghz->txrx,
            subghz->last_settings->frequency,
            subghz->last_settings->preset_index,
            subghz->tx_power);
        subghz->history = subghz_history_alloc();
        subghz->history_mutex = furi_mutex_alloc(FuriMutexTypeNormal);
    }

    subghz_rx_key_state_set(subghz, SubGhzRxKeyStateIDLE);

    if(!alloc_for_tx_only) {
        subghz->remove_duplicates = subghz->last_settings->remove_duplicates;
        subghz->ignore_filter = subghz->last_settings->ignore_filter;
        subghz->filter = subghz->last_settings->filter;
        subghz->tx_power = subghz->last_settings->tx_power;
    } else {
        subghz->filter = SubGhzProtocolFlag_Decodable;
        subghz->ignore_filter = 0x0;
        subghz->remove_duplicates = false;
        subghz->tx_power = 0;
    }

    subghz_txrx_receiver_set_filter(subghz->txrx, subghz->filter);
    subghz_txrx_receiver_set_ignore_filter(subghz->txrx, subghz->ignore_filter);
    subghz_txrx_set_need_save_callback(subghz->txrx, subghz_save_to_file, subghz);

    if(!alloc_for_tx_only) {
        if(!float_is_equal(subghz->last_settings->rssi, 0)) {
            subghz_threshold_rssi_set(subghz->threshold_rssi, subghz->last_settings->rssi);
        } else {
            subghz->last_settings->rssi = SUBGHZ_LAST_SETTING_FREQUENCY_ANALYZER_TRIGGER;
        }
    }
#else
    subghz->gen_info = malloc(sizeof(GenInfo));
#endif
#if SUBGHZ_MEASURE_LOADING
    load_ticks = furi_get_tick() - load_ticks;
    FURI_LOG_I(TAG, "Loaded: %ld ms.", load_ticks);
#endif
    //Init Error_str
    subghz->error_str = furi_string_alloc();

#ifndef SUBGHZ_ADD_MANUALLY
    if(subghz->last_settings->gps_baudrate != 0) {
        subghz->gps = subghz_gps_plugin_init(subghz->last_settings->gps_baudrate);
    }
#endif

    return subghz;
}

void subghz_free(SubGhz* subghz, bool alloc_for_tx_only) {
    furi_assert(subghz);

#ifndef SUBGHZ_ADD_MANUALLY
    if(subghz->rpc_ctx) {
        rpc_system_app_set_callback(subghz->rpc_ctx, NULL, NULL);
        rpc_system_app_send_exited(subghz->rpc_ctx);
        subghz_blink_stop(subghz);
        subghz->rpc_ctx = NULL;
    }

    subghz_txrx_speaker_off(subghz->txrx);
    subghz_txrx_stop(subghz->txrx);
    subghz_txrx_sleep(subghz->txrx);
#endif

    //Dialog
    furi_record_close(RECORD_DIALOGS);

    if(!alloc_for_tx_only) {
        // Submenu
        view_dispatcher_remove_view(subghz->view_dispatcher, SubGhzViewIdMenu);
        submenu_free(subghz->submenu);
    }

    // Release any lazily allocated views still attached (e.g. closed via loader/RPC).
    static const SubGhzViewId lazy_views[] = {
        SubGhzViewIdPopup,
        SubGhzViewIdTextInput,
        SubGhzViewIdByteInput,
        SubGhzViewIdNumberInput,
        SubGhzViewIdWidget,
        SubGhzViewIdVariableItemList,
#ifndef SUBGHZ_ADD_MANUALLY
        SubGhzViewIdReceiver,
        SubGhzViewIdReceiverInfo,
        SubGhzViewIdTransmitter,
        SubGhzViewIdFrequencyAnalyzer,
        SubGhzViewIdReadRAW,
        SubGhzViewIdCompare,
#endif
    };
    for(size_t i = 0; i < COUNT_OF(lazy_views); i++) {
        subghz_free_lazy_view(subghz, lazy_views[i]);
    }

    // Scene manager
    scene_manager_free(subghz->scene_manager);

    // View Dispatcher
    view_dispatcher_free(subghz->view_dispatcher);

    // GUI
    furi_record_close(RECORD_GUI);
    subghz->gui = NULL;

#ifndef SUBGHZ_ADD_MANUALLY
    // threshold rssi
    subghz_threshold_rssi_free(subghz->threshold_rssi);

    if(!alloc_for_tx_only) {
        subghz_history_free(subghz->history);
        furi_mutex_free(subghz->history_mutex);
    }

#else
    free(subghz->gen_info);
#endif

    //TxRx
    subghz_txrx_free(subghz->txrx);

    //Error string
    furi_string_free(subghz->error_str);

    // Notifications
    furi_record_close(RECORD_NOTIFICATION);
    subghz->notifications = NULL;

    // Path strings
    furi_string_free(subghz->file_path);
    furi_string_free(subghz->file_path_tmp);

#ifndef SUBGHZ_ADD_MANUALLY
    // GPS
    if(subghz->gps) {
        subghz_gps_plugin_deinit(subghz->gps);
    }

    subghz_last_settings_free(subghz->last_settings);
#endif

    // The rest
    free(subghz);
}

#ifndef SUBGHZ_ADD_MANUALLY
int32_t subghz_app(char* p) {
    enum SubmenuIndex start_scene_state = 0;
    if(p) {
        if(!strcmp(p, "AddManually")) {
            start_scene_state = SubmenuIndexAddManually;
            p = NULL;
        } else if(!strcmp(p, "AddManuallyAdvanced")) {
            start_scene_state = SubmenuIndexAddManuallyAdvanced;
            p = NULL;
        }
    }

    bool alloc_for_tx;
    if(p && strlen(p)) {
        alloc_for_tx = true;
    } else {
        alloc_for_tx = false;
    }

    SubGhz* subghz = subghz_alloc(alloc_for_tx);

    if(alloc_for_tx) {
        subghz->raw_send_only = true;
    } else {
        subghz->raw_send_only = false;
    }

    // Check argument and run corresponding scene
    bool is_favorite = process_favorite_launch(&p) && momentum_settings.favorite_timeout;
    if(p && strlen(p)) {
        uint32_t rpc_ctx = 0;

        if(sscanf(p, "RPC %lX", &rpc_ctx) == 1) {
            subghz->rpc_ctx = (void*)rpc_ctx;
            rpc_system_app_set_callback(subghz->rpc_ctx, subghz_rpc_command_callback, subghz);
            rpc_system_app_send_started(subghz->rpc_ctx);
            view_dispatcher_attach_to_gui(
                subghz->view_dispatcher, subghz->gui, ViewDispatcherTypeDesktop);
            scene_manager_next_scene(subghz->scene_manager, SubGhzSceneRpc);
        } else {
            view_dispatcher_attach_to_gui(
                subghz->view_dispatcher, subghz->gui, ViewDispatcherTypeFullscreen);
            if(subghz_key_load(subghz, p, true)) {
                furi_string_set(subghz->file_path, (const char*)p);

                subghz->fav_timeout = is_favorite;
                if(subghz_get_load_type_file(subghz) == SubGhzLoadTypeFileRaw) {
                    //Load Raw TX
                    subghz_rx_key_state_set(subghz, SubGhzRxKeyStateRAWLoad);
                    scene_manager_next_scene(subghz->scene_manager, SubGhzSceneReadRAW);
                } else {
                    //Load transmitter TX
                    scene_manager_next_scene(subghz->scene_manager, SubGhzSceneTransmitter);
                }
            } else {
                //exit app
                scene_manager_stop(subghz->scene_manager);
                view_dispatcher_stop(subghz->view_dispatcher);
            }
        }
    } else {
        view_dispatcher_attach_to_gui(
            subghz->view_dispatcher, subghz->gui, ViewDispatcherTypeFullscreen);
        furi_string_set(subghz->file_path, SUBGHZ_APP_FOLDER);
        scene_manager_set_scene_state(subghz->scene_manager, SubGhzSceneStart, start_scene_state);
        if(subghz_txrx_is_database_loaded(subghz->txrx)) {
            scene_manager_next_scene(subghz->scene_manager, SubGhzSceneStart);
        } else {
            scene_manager_set_scene_state(
                subghz->scene_manager, SubGhzSceneShowError, SubGhzCustomEventManagerSet);
            furi_string_set(
                subghz->error_str,
                "No SD card or\ndatabase found.\nSome app function\nmay be reduced.");
            scene_manager_next_scene(subghz->scene_manager, SubGhzSceneShowError);
        }
    }

    furi_hal_power_suppress_charge_enter();

    view_dispatcher_run(subghz->view_dispatcher);

    scene_manager_stop(subghz->scene_manager);

    if(subghz->timer) {
        furi_timer_stop(subghz->timer);
        furi_timer_free(subghz->timer);
    }

    furi_hal_power_suppress_charge_exit();

    subghz_free(subghz, alloc_for_tx);

    return 0;
}
#else
int32_t subghz_add_manually(void* p) {
    enum SubmenuIndex add_manually_scene_state = 0;
    if(p) {
        if(!strcmp(p, "AddManually")) {
            add_manually_scene_state = SubmenuIndexAddManually;
        } else if(!strcmp(p, "AddManuallyAdvanced")) {
            add_manually_scene_state = SubmenuIndexAddManuallyAdvanced;
        }
    }
    if(!add_manually_scene_state) return 0;

    bool alloc_for_tx = false;
    SubGhz* subghz = subghz_alloc(alloc_for_tx);
    UNUSED(subghz_rpc_command_callback);
    UNUSED(subghz_load_custom_presets);

    scene_manager_set_scene_state(
        subghz->scene_manager, SubGhzSceneSetType, add_manually_scene_state);

    view_dispatcher_attach_to_gui(
        subghz->view_dispatcher, subghz->gui, ViewDispatcherTypeFullscreen);
    furi_string_set(subghz->file_path, SUBGHZ_APP_FOLDER);
    scene_manager_next_scene(subghz->scene_manager, SubGhzSceneSetType);

    view_dispatcher_run(subghz->view_dispatcher);

    scene_manager_stop(subghz->scene_manager);

    subghz_free(subghz, alloc_for_tx);

    return 0;
}
#endif
