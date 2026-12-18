#include "../subghz_i.h"

#include <lib/subghz/blocks/custom_btn.h>

#include "applications/main/subghz/helpers/subghz_txrx_i.h"
#include <lib/subghz/blocks/generic.h>

#define TAG "SubGhzSceneReceiverInfo"

static void subghz_scene_receiver_info_callback(SubGhzCustomEvent event, void* context) {
    furi_assert(context);
    SubGhz* subghz = context;
    view_dispatcher_send_custom_event(subghz->view_dispatcher, event);
}

static uint16_t subghz_scene_receiver_info_clamp_index(SubGhz* subghz) {
    uint16_t history_total = subghz_history_get_item(subghz->history);
    if(history_total == 0) {
        subghz->idx_menu_chosen = 0;
    } else if(subghz->idx_menu_chosen >= history_total) {
        subghz->idx_menu_chosen = history_total - 1;
    }
    return history_total;
}

static bool subghz_scene_receiver_info_update_parser(void* context) {
    SubGhz* subghz = context;

    if(subghz_scene_receiver_info_clamp_index(subghz) == 0) {
        return false;
    }

    if(subghz_txrx_load_decoder_by_name_protocol(
           subghz->txrx,
           subghz_history_get_protocol_name(subghz->history, subghz->idx_menu_chosen))) {
        // we are trying to deserialize without checking for errors, since it is assumed that we just received this chignal
        subghz_protocol_decoder_base_deserialize(
            subghz_txrx_get_decoder(subghz->txrx),
            subghz_history_get_raw_data(subghz->history, subghz->idx_menu_chosen));

        SubGhzRadioPreset* preset =
            subghz_history_get_radio_preset(subghz->history, subghz->idx_menu_chosen);
        if(!preset) {
            return false;
        }

        //Edit TX power, if necessary.
        subghz_txrx_set_tx_power(preset->data, preset->data_size, subghz->tx_power);

        subghz_txrx_set_preset(
            subghz->txrx,
            furi_string_get_cstr(preset->name),
            preset->frequency,
            NAN,
            NAN,
            preset->data,
            preset->data_size);

        return true;
    }
    return false;
}

static void subghz_scene_receiver_info_draw_view(SubGhz* subghz) {
    if(subghz_scene_receiver_info_update_parser(subghz)) {
        FuriString* frequency_str = furi_string_alloc();
        FuriString* modulation_str = furi_string_alloc();
        FuriString* text = furi_string_alloc();

        subghz_txrx_get_frequency_and_modulation(
            subghz->txrx, frequency_str, modulation_str, false);
        subghz_protocol_decoder_base_get_string(subghz_txrx_get_decoder(subghz->txrx), text);

        uint16_t history_total = subghz_history_get_item(subghz->history);
        // Removed static check
        bool can_send = subghz_txrx_protocol_is_transmittable(subghz->txrx, false);
        bool can_save = subghz_txrx_protocol_is_serializable(subghz->txrx);

        subghz_view_receiver_info_set_data(
            subghz->subghz_receiver_info,
            furi_string_get_cstr(text),
            furi_string_get_cstr(frequency_str),
            furi_string_get_cstr(modulation_str),
            subghz->idx_menu_chosen,
            history_total,
            can_send,
            can_save,
            subghz->gps != NULL);

        furi_string_free(frequency_str);
        furi_string_free(modulation_str);
        furi_string_free(text);
    } else {
        uint16_t history_total = subghz_history_get_item(subghz->history);
        subghz_view_receiver_info_set_error(
            subghz->subghz_receiver_info, subghz->idx_menu_chosen, history_total);
    }
}

void subghz_scene_receiver_info_on_enter(void* context) {
    SubGhz* subghz = context;

    subghz_custom_btns_reset();
    subghz_get_receiver_info(subghz);
    subghz_view_receiver_info_set_callback(
        subghz->subghz_receiver_info, subghz_scene_receiver_info_callback, subghz);

    subghz_scene_receiver_info_draw_view(subghz);
    view_dispatcher_switch_to_view(subghz->view_dispatcher, SubGhzViewIdReceiverInfo);

    if(!subghz_history_full(subghz->history) &&
       !scene_manager_has_previous_scene(subghz->scene_manager, SubGhzSceneDecodeRAW)) {
        subghz->state_notifications = SubGhzNotificationStateRx;
    }
}

bool subghz_scene_receiver_info_on_event(void* context, SceneManagerEvent event) {
    SubGhz* subghz = context;
    if(event.type == SceneManagerEventTypeCustom) {
        if(event.event == SubGhzCustomEventSceneReceiverInfoTxStart) {
            if(!subghz_scene_receiver_info_update_parser(subghz)) {
                return false;
            }
            //CC1101 Stop RX -> Start TX
            subghz_txrx_hopper_pause(subghz->txrx);
            // key concept: we start endless TX until user release OK button, and after this we send last
            // protocols repeats - this guarantee that one press OK will
            // be guarantee send the required minimum protocol data packets
            // for all of this we use subghz_block_generic_global.endless_tx in protocols _yield function.
            subghz->state_notifications = SubGhzNotificationStateTx;
            subghz_block_generic_global.endless_tx = true;
            if(!subghz_tx_start(
                   subghz,
                   subghz_history_get_raw_data(subghz->history, subghz->idx_menu_chosen))) {
                subghz_txrx_rx_start(subghz->txrx);
                subghz_txrx_hopper_unpause(subghz->txrx);
                subghz->state_notifications = SubGhzNotificationStateRx;
                subghz_block_generic_global.endless_tx = false;
            }
            return true;
        } else if(event.event == SubGhzCustomEventSceneReceiverInfoTxStop) {
            //CC1101 Stop Tx -> next tick event Start RX
            // user release OK
            // we switch off endless_tx - that mean protocols yield finish endless transmission,
            // send upload "repeat=xx" times, and after will be stoped by the tick event down in this code
            subghz->state_notifications = SubGhzNotificationStateTxWait;
            subghz_block_generic_global.endless_tx = false;

            return true;
        } else if(event.event == SubGhzCustomEventSceneReceiverInfoSave) {
            //CC1101 Stop RX -> Save
            subghz->state_notifications = SubGhzNotificationStateIDLE;
            subghz_txrx_hopper_set_state(subghz->txrx, SubGhzHopperStateOFF);

            subghz_txrx_stop(subghz->txrx);
            if(!subghz_scene_receiver_info_update_parser(subghz)) {
                return false;
            }

            if(subghz_txrx_protocol_is_serializable(subghz->txrx)) {
                subghz_file_name_clear(subghz);

                subghz->save_datetime =
                    subghz_history_get_datetime(subghz->history, subghz->idx_menu_chosen);
                subghz->save_datetime_set = true;
                scene_manager_next_scene(subghz->scene_manager, SubGhzSceneSaveName);
            }
            return true;
        } else if(event.event == SubGhzCustomEventSceneReceiverInfoSats) {
            if(subghz->gps && subghz_scene_receiver_info_clamp_index(subghz) > 0) {
                scene_manager_set_scene_state(subghz->scene_manager, SubGhzSceneShowGps, false);
                scene_manager_next_scene(subghz->scene_manager, SubGhzSceneShowGps);
                return true;
            } else {
                return false;
            }
        } else if(event.event == SubGhzCustomEventSceneReceiverInfoPrev) {
            if(subghz->state_notifications == SubGhzNotificationStateTx ||
               subghz->state_notifications == SubGhzNotificationStateTxWait) {
                return true;
            }
            uint16_t history_total = subghz_history_get_item(subghz->history);
            if(history_total == 0) {
                subghz->idx_menu_chosen = 0;
                subghz_custom_btns_reset();
                subghz_scene_receiver_info_draw_view(subghz);
            } else if(subghz->idx_menu_chosen >= history_total) {
                subghz->idx_menu_chosen = history_total - 1;
                subghz_custom_btns_reset();
                subghz_scene_receiver_info_draw_view(subghz);
            } else if(subghz->idx_menu_chosen > 0) {
                subghz->idx_menu_chosen--;
                subghz_custom_btns_reset();
                subghz_scene_receiver_info_draw_view(subghz);
            }
            return true;
        } else if(event.event == SubGhzCustomEventSceneReceiverInfoNext) {
            if(subghz->state_notifications == SubGhzNotificationStateTx ||
               subghz->state_notifications == SubGhzNotificationStateTxWait) {
                return true;
            }
            uint16_t history_total = subghz_history_get_item(subghz->history);
            if(history_total == 0) {
                subghz->idx_menu_chosen = 0;
                subghz_custom_btns_reset();
                subghz_scene_receiver_info_draw_view(subghz);
            } else if(subghz->idx_menu_chosen >= history_total) {
                subghz->idx_menu_chosen = history_total - 1;
                subghz_custom_btns_reset();
                subghz_scene_receiver_info_draw_view(subghz);
            } else if(subghz->idx_menu_chosen + 1 < history_total) {
                subghz->idx_menu_chosen++;
                subghz_custom_btns_reset();
                subghz_scene_receiver_info_draw_view(subghz);
            }
            return true;
        }
    } else if(event.type == SceneManagerEventTypeTick) {
        if(subghz_txrx_hopper_get_state(subghz->txrx) != SubGhzHopperStateOFF) {
            subghz_txrx_hopper_update(subghz->txrx, subghz->last_settings->hopping_threshold);
        }
        switch(subghz->state_notifications) {
        case SubGhzNotificationStateTx:
            notification_message(subghz->notifications, &sequence_blink_magenta_10);
            break;
        case SubGhzNotificationStateRx:
            if(subghz->gps) {
                if(subghz->gps->satellites > 0) {
                    notification_message(subghz->notifications, &sequence_blink_green_10);
                } else {
                    notification_message(subghz->notifications, &sequence_blink_red_10);
                }
            } else {
                notification_message(subghz->notifications, &sequence_blink_cyan_10);
            }
            break;
        case SubGhzNotificationStateRxDone: {
            notification_message(subghz->notifications, &sequence_blink_green_100);
            subghz->state_notifications = SubGhzNotificationStateRx;
            uint16_t history_total = subghz_scene_receiver_info_clamp_index(subghz);
            subghz_view_receiver_info_update_index(
                subghz->subghz_receiver_info, subghz->idx_menu_chosen, history_total);
            break;
        }
        case SubGhzNotificationStateTxWait:
            // we wait until hardware TX finished and after stop TX and start RX, else just blink led
            if(!subghz_devices_is_async_complete_tx(subghz->txrx->radio_device)) {
                notification_message(subghz->notifications, &sequence_blink_magenta_10);
            } else {
                subghz_txrx_stop(subghz->txrx);
                // update screen
                subghz_scene_receiver_info_draw_view(subghz);

                subghz->state_notifications = SubGhzNotificationStateIDLE;

                if(!scene_manager_has_previous_scene(subghz->scene_manager, SubGhzSceneDecodeRAW)) {
                    subghz_txrx_rx_start(subghz->txrx);
                    subghz_txrx_hopper_unpause(subghz->txrx);
                    if(!subghz_history_full(subghz->history)) {
                        subghz->state_notifications = SubGhzNotificationStateRx;
                    }
                }
            }
            break;
        default:
            break;
        }
    }
    return false;
}

void subghz_scene_receiver_info_on_exit(void* context) {
    SubGhz* subghz = context;

    subghz_release_lazy_view(subghz, SubGhzViewIdReceiverInfo);
    subghz_txrx_reset_dynamic_and_custom_btns(subghz->txrx);
}
