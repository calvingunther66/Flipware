#pragma once

#include "helpers/subghz_types.h"
#include "helpers/subghz_gen_info.h"
#include <lib/subghz/types.h>
#include "subghz.h"
#include "views/receiver.h"
#include "views/receiver_info.h"
#include "views/transmitter.h"
#include "views/subghz_frequency_analyzer.h"
#include "views/subghz_read_raw.h"
#include "views/subghz_compare.h"

#include <gui/gui.h>
#include <assets_icons.h>
#include <dialogs/dialogs.h>
#include <gui/scene_manager.h>
#include <notification/notification_messages.h>
#include <gui/view_dispatcher.h>
#include <gui/modules/submenu.h>
#include <gui/modules/popup.h>
#include <gui/modules/text_input.h>
#include <gui/modules/byte_input.h>
#include <gui/modules/number_input.h>
#include <gui/modules/widget.h>

#include <subghz/scenes/subghz_scene.h>
#include <lib/subghz/subghz_worker.h>
#include <lib/subghz/subghz_file_encoder_worker.h>
#include <lib/subghz/subghz_setting.h>
#include <lib/subghz/receiver.h>
#include <lib/subghz/transmitter.h>

#include "subghz_history.h"
#include "subghz_last_settings.h"

#include <gui/modules/variable_item_list.h>
#include <lib/toolbox/path.h>

#include "rpc/rpc_app.h"

#include <power/power_service/power.h>

#include "helpers/subghz_threshold_rssi.h"

#include "helpers/subghz_txrx.h"
#include "helpers/subghz_gps.h"

#define SUBGHZ_MAX_LEN_NAME    64
#define SUBGHZ_EXT_PRESET_NAME true
#define SUBGHZ_MEASURE_LOADING false

struct SubGhz {
    Gui* gui;
    NotificationApp* notifications;

    SubGhzTxRx* txrx;

    SceneManager* scene_manager;
    ViewDispatcher* view_dispatcher;
    SubGhzViewId current_view;
    uint32_t views_to_release;

    Submenu* submenu;
    Popup* popup;
    TextInput* text_input;
    ByteInput* byte_input;
    NumberInput* number_input;
    Widget* widget;
    DialogsApp* dialogs;
    FuriString* file_path;
    FuriString* file_path_tmp;
    char file_name_tmp[SUBGHZ_MAX_LEN_NAME];
    SubGhzNotificationState state_notifications;

    SubGhzViewReceiver* subghz_receiver;
    SubGhzViewReceiverInfo* subghz_receiver_info;
    SubGhzViewTransmitter* subghz_transmitter;
    VariableItemList* variable_item_list;

    SubGhzFrequencyAnalyzer* subghz_frequency_analyzer;
    SubGhzReadRAW* subghz_read_raw;
    SubGhzViewCompare* subghz_compare;
    bool raw_send_only;

    bool save_datetime_set;
    DateTime save_datetime;

    SubGhzLastSettings* last_settings;

    SubGhzProtocolFlag filter;
    SubGhzProtocolFilter ignore_filter;
    bool remove_duplicates;
    FuriString* error_str;
    SubGhzLock lock;

    GenInfo* gen_info;

    SubGhzFileEncoderWorker* decode_raw_file_worker_encoder;

    SubGhzThresholdRssi* threshold_rssi;
    SubGhzRxKeyState rx_key_state;
    SubGhzHistory* history;
    // Between the app and the radio worker, which adds what it receives to the history and,
    // while it is shown, to subghz_receiver's list
    FuriMutex* history_mutex;
    bool receiver_list_shown;
    SubGhzGPS* gps;
    SubGhzRepeaterState repeater;
    bool repeater_bin_raw_was_off;

    uint16_t idx_menu_chosen;
    SubGhzLoadTypeFile load_type_file;

    bool fav_timeout;
    FuriTimer* timer;

    uint8_t tx_power;
    void* rpc_ctx;
};

void subghz_blink_start(SubGhz* subghz);
void subghz_blink_stop(SubGhz* subghz);

bool subghz_tx_start(SubGhz* subghz, FlipperFormat* flipper_format);
void subghz_dialog_message_freq_error(SubGhz* subghz, SubGhzTx can_tx);

bool subghz_key_load(SubGhz* subghz, const char* file_path, bool show_dialog);
bool subghz_save_protocol_to_file(
    SubGhz* subghz,
    FlipperFormat* flipper_format,
    const char* dev_file_name);
void subghz_save_to_file(void* context);
bool subghz_load_protocol_from_file(SubGhz* subghz);
bool subghz_rename_file(SubGhz* subghz);
bool subghz_file_available(SubGhz* subghz);
bool subghz_delete_file(SubGhz* subghz);
void subghz_file_name_clear(SubGhz* subghz);
bool subghz_path_is_file(FuriString* path);
SubGhzLoadTypeFile subghz_get_load_type_file(SubGhz* subghz);

void subghz_lock(SubGhz* subghz);
void subghz_unlock(SubGhz* subghz);
bool subghz_is_locked(SubGhz* subghz);

void subghz_rx_key_state_set(SubGhz* subghz, SubGhzRxKeyState state);
SubGhzRxKeyState subghz_rx_key_state_get(SubGhz* subghz);

Popup* subghz_get_popup(SubGhz* subghz);
TextInput* subghz_get_text_input(SubGhz* subghz);
ByteInput* subghz_get_byte_input(SubGhz* subghz);
NumberInput* subghz_get_number_input(SubGhz* subghz);
Widget* subghz_get_widget(SubGhz* subghz);
VariableItemList* subghz_get_variable_item_list(SubGhz* subghz);
#ifndef SUBGHZ_ADD_MANUALLY
SubGhzViewReceiver* subghz_get_receiver(SubGhz* subghz);
SubGhzViewReceiverInfo* subghz_get_receiver_info(SubGhz* subghz);
SubGhzViewTransmitter* subghz_get_transmitter(SubGhz* subghz);
SubGhzFrequencyAnalyzer* subghz_get_frequency_analyzer(SubGhz* subghz);
SubGhzReadRAW* subghz_get_read_raw(SubGhz* subghz);
#endif
/** Free a view made by its getter, now or, if it is on screen, once another one is shown */
void subghz_release_lazy_view(SubGhz* subghz, SubGhzViewId view_id);
/** Show a view. Scenes use this and not the view dispatcher, see subghz_release_lazy_view() */
void subghz_switch_to_view(SubGhz* subghz, SubGhzViewId view_id);

extern const NotificationSequence subghz_sequence_rx;
extern const NotificationSequence subghz_sequence_rx_locked;
