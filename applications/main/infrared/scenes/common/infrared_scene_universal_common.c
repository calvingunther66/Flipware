#include "../../infrared_app_i.h"

#include "infrared_scene_universal_common.h"

#include <dolphin/dolphin.h>
#include <furi_hal_rtc.h>

typedef struct {
    uint8_t matrix_x;
    uint8_t matrix_y;
    uint8_t x;
    uint8_t y;
    const Icon* icon;
    const Icon* icon_selected;
    const Icon* icon_imperial;
    const Icon* icon_imperial_selected;
    const char* record_name;
} InfraredUniversalButtonDesc;

typedef struct {
    uint8_t x;
    uint8_t y;
    const Icon* icon;
} InfraredUniversalIconDesc;

typedef struct {
    const char* submenu_label;
    const char* db_filename;
    const char* header_label;
    uint8_t header_x;
    uint8_t header_y;
    Font header_font;
    uint8_t reserve_x;
    uint8_t reserve_y;
    const InfraredUniversalButtonDesc* buttons;
    size_t button_count;
    const InfraredUniversalIconDesc* icons;
    size_t icon_count;
} InfraredUniversalRemoteDesc;

static const InfraredUniversalButtonDesc universal_tv_buttons[] = {
    {0, 0, 6, 16, &I_power_19x20, &I_power_hover_19x20, NULL, NULL, "Power"},
    {1, 0, 39, 16, &I_mute_19x20, &I_mute_hover_19x20, NULL, NULL, "Mute"},
    {1, 1, 38, 53, &I_volup_24x21, &I_volup_hover_24x21, NULL, NULL, "Vol_up"},
    {0, 1, 3, 53, &I_ch_up_24x21, &I_ch_up_hover_24x21, NULL, NULL, "Ch_next"},
    {1, 2, 38, 91, &I_voldown_24x21, &I_voldown_hover_24x21, NULL, NULL, "Vol_dn"},
    {0, 2, 3, 91, &I_ch_down_24x21, &I_ch_down_hover_24x21, NULL, NULL, "Ch_prev"},
};

static const InfraredUniversalIconDesc universal_tv_icons[] = {
    {4, 38, &I_power_text_24x5},
    {39, 38, &I_mute_text_19x5},
    {0, 66, &I_ch_text_31x34},
    {35, 66, &I_vol_tv_text_29x34},
};

static const InfraredUniversalButtonDesc universal_projector_buttons[] = {
    {0, 0, 6, 24, &I_power_19x20, &I_power_hover_19x20, NULL, NULL, "Power"},
    {1, 0, 39, 24, &I_mute_19x20, &I_mute_hover_19x20, NULL, NULL, "Mute"},
    {1, 1, 37, 55, &I_volup_24x21, &I_volup_hover_24x21, NULL, NULL, "Vol_up"},
    {1, 2, 37, 89, &I_voldown_24x21, &I_voldown_hover_24x21, NULL, NULL, "Vol_dn"},
    {0, 1, 6, 58, &I_play_19x20, &I_play_hover_19x20, NULL, NULL, "Play"},
    {0, 2, 6, 87, &I_pause_19x20, &I_pause_hover_19x20, NULL, NULL, "Pause"},
};

static const InfraredUniversalIconDesc universal_projector_icons[] = {
    {4, 46, &I_power_text_24x5},
    {39, 46, &I_mute_text_19x5},
    {6, 80, &I_play_text_19x5},
    {4, 109, &I_pause_text_23x5},
    {34, 68, &I_vol_ac_text_30x30},
};

static const InfraredUniversalButtonDesc universal_audio_buttons[] = {
    {0, 0, 6, 13, &I_power_19x20, &I_power_hover_19x20, NULL, NULL, "Power"},
    {1, 0, 39, 13, &I_mute_19x20, &I_mute_hover_19x20, NULL, NULL, "Mute"},
    {0, 1, 6, 42, &I_play_19x20, &I_play_hover_19x20, NULL, NULL, "Play"},
    {0, 2, 6, 71, &I_pause_19x20, &I_pause_hover_19x20, NULL, NULL, "Pause"},
    {0, 3, 6, 101, &I_prev_19x20, &I_prev_hover_19x20, NULL, NULL, "Prev"},
    {1, 3, 39, 101, &I_next_19x20, &I_next_hover_19x20, NULL, NULL, "Next"},
    {1, 2, 37, 77, &I_voldown_24x21, &I_voldown_hover_24x21, NULL, NULL, "Vol_dn"},
    {1, 1, 37, 43, &I_volup_24x21, &I_volup_hover_24x21, NULL, NULL, "Vol_up"},
};

static const InfraredUniversalIconDesc universal_audio_icons[] = {
    {4, 35, &I_power_text_24x5},
    {39, 35, &I_mute_text_19x5},
    {6, 64, &I_play_text_19x5},
    {4, 93, &I_pause_text_23x5},
    {6, 123, &I_prev_text_19x5},
    {39, 123, &I_next_text_19x6},
    {34, 56, &I_vol_ac_text_30x30},
};

static const InfraredUniversalButtonDesc universal_ac_buttons[] = {
    {0, 0, 6, 15, &I_off_19x20, &I_off_hover_19x20, NULL, NULL, "Off"},
    {1, 0, 39, 15, &I_dry_19x20, &I_dry_hover_19x20, NULL, NULL, "Dh"},
    {0, 1, 3, 49, &I_max_24x23, &I_max_hover_24x23, NULL, NULL, "Cool_hi"},
    {1, 1, 37, 49, &I_max_24x23, &I_max_hover_24x23, NULL, NULL, "Heat_hi"},
    {0,
     2,
     3,
     100,
     &I_celsius_24x23,
     &I_celsius_hover_24x23,
     &I_fahren_24x23,
     &I_fahren_hover_24x23,
     "Cool_lo"},
    {1,
     2,
     37,
     100,
     &I_celsius_24x23,
     &I_celsius_hover_24x23,
     &I_fahren_24x23,
     &I_fahren_hover_24x23,
     "Heat_lo"},
};

static const InfraredUniversalIconDesc universal_ac_icons[] = {
    {10, 37, &I_off_text_12x5},
    {41, 37, &I_dry_text_15x5},
    {0, 60, &I_cool_30x51},
    {34, 60, &I_heat_30x51},
};

static const InfraredUniversalButtonDesc universal_leds_buttons[] = {
    {0, 0, 10, 12, &I_power_19x20, &I_power_hover_19x20, NULL, NULL, "Power_on"},
    {1, 0, 35, 12, &I_off_19x20, &I_off_hover_19x20, NULL, NULL, "Power_off"},
    {0, 1, 10, 42, &I_plus_19x20, &I_plus_hover_19x20, NULL, NULL, "Brightness_up"},
    {1, 1, 35, 42, &I_minus_19x20, &I_minus_hover_19x20, NULL, NULL, "Brightness_dn"},
    {0, 2, 10, 74, &I_red_19x20, &I_red_hover_19x20, NULL, NULL, "Red"},
    {1, 2, 35, 74, &I_green_19x20, &I_green_hover_19x20, NULL, NULL, "Green"},
    {0, 3, 10, 99, &I_blue_19x20, &I_blue_hover_19x20, NULL, NULL, "Blue"},
    {1, 3, 35, 99, &I_white_19x20, &I_white_hover_19x20, NULL, NULL, "White"},
};

static const InfraredUniversalIconDesc universal_leds_icons[] = {
    {15, 34, &I_on_text_9x5},
    {38, 34, &I_off_text_12x5},
    {12, 64, &I_brightness_text_40x5},
    {19, 121, &I_color_text_24x5},
};

static const InfraredUniversalButtonDesc universal_fan_buttons[] = {
    {0, 0, 6, 24, &I_power_19x20, &I_power_hover_19x20, NULL, NULL, "Power"},
    {1, 0, 39, 24, &I_mode_19x20, &I_mode_hover_19x20, NULL, NULL, "Mode"},
    {1, 1, 37, 55, &I_volup_24x21, &I_volup_hover_24x21, NULL, NULL, "Speed_up"},
    {1, 2, 37, 89, &I_voldown_24x21, &I_voldown_hover_24x21, NULL, NULL, "Speed_dn"},
    {0, 1, 6, 58, &I_rotate_19x20, &I_rotate_hover_19x20, NULL, NULL, "Rotate"},
    {0, 2, 6, 87, &I_timer_19x20, &I_timer_hover_19x20, NULL, NULL, "Timer"},
};

static const InfraredUniversalIconDesc universal_fan_icons[] = {
    {4, 46, &I_power_text_24x5},
    {39, 46, &I_mode_text_20x5},
    {4, 80, &I_rotate_text_24x5},
    {4, 109, &I_timer_text_23x5},
    {34, 68, &I_speed_text_30x30},
};

static const InfraredUniversalButtonDesc universal_bluray_buttons[] = {
    {0, 0, 6, 13, &I_power_19x20, &I_power_hover_19x20, NULL, NULL, "Power"},
    {1, 0, 39, 13, &I_eject_19x20, &I_eject_hover_19x20, NULL, NULL, "Eject"},
    {0, 1, 6, 42, &I_play_19x20, &I_play_hover_19x20, NULL, NULL, "Play"},
    {1, 1, 39, 42, &I_pause_19x20, &I_pause_hover_19x20, NULL, NULL, "Pause"},
    {0, 2, 6, 71, &I_fast_backward_19x20, &I_fast_backward_hover_19x20, NULL, NULL, "Fast_ba"},
    {1, 2, 39, 71, &I_fast_f_19x20, &I_fast_f_hover_19x20, NULL, NULL, "Fast_fo"},
    {0, 3, 6, 101, &I_ok_19x20, &I_ok_hover_19x20, NULL, NULL, "Ok"},
    {1, 3, 39, 101, &I_subtitle_19x20, &I_subtitle_hover_19x20, NULL, NULL, "Subtitle"},
};

static const InfraredUniversalIconDesc universal_bluray_icons[] = {
    {4, 35, &I_power_text_24x5},
    {39, 35, &I_eject_text_19x5},
    {6, 64, &I_play_text_19x5},
    {37, 64, &I_pause_text_23x5},
    {4, 93, &I_fast_backward_text_19x6},
    {39, 93, &I_fast_f_text_19x6},
    {6, 123, &I_ok_text_19x5},
    {39, 123, &I_subtitle_text_19x5},
};

static const InfraredUniversalButtonDesc universal_monitor_buttons[] = {
    {0, 0, 6, 24, &I_power_19x20, &I_power_hover_19x20, NULL, NULL, "POWER"},
    {1, 0, 38, 24, &I_input_19x20, &I_input_hover_19x20, NULL, NULL, "SOURCE"},
    {0, 1, 6, 58, &I_mode_19x20, &I_mode_hover_19x20, NULL, NULL, "MENU"},
    {1, 1, 38, 58, &I_exit_19x20, &I_exit_hover_19x20, NULL, NULL, "EXIT"},
};

static const InfraredUniversalIconDesc universal_monitor_icons[] = {
    {4, 46, &I_power_text_24x5},
    {36, 46, &I_input_text_24x5},
    {6, 80, &I_menu_text_20x5},
    {39, 80, &I_exit_text_18x5},
};

static const InfraredUniversalButtonDesc universal_digital_sign_buttons[] = {
    {0, 0, 6, 24, &I_power_19x20, &I_power_hover_19x20, NULL, NULL, "POWER"},
    {1, 0, 38, 24, &I_input_19x20, &I_input_hover_19x20, NULL, NULL, "SOURCE"},
    {0, 1, 6, 58, &I_play_19x20, &I_play_hover_19x20, NULL, NULL, "PLAY"},
    {1, 1, 38, 58, &I_stop_19x20, &I_stop_hover_19x20, NULL, NULL, "STOP"},
};

static const InfraredUniversalIconDesc universal_digital_sign_icons[] = {
    {4, 46, &I_power_text_24x5},
    {36, 46, &I_input_text_24x5},
    {6, 80, &I_play_text_19x5},
    {38, 80, &I_stop_text_19x5},
};

static const InfraredUniversalRemoteDesc universal_remotes[] = {
    {
        .submenu_label = "TVs",
        .db_filename = EXT_PATH("infrared/assets/tv.ir"),
        .header_label = "TVs",
        .header_x = 22,
        .header_y = 10,
        .header_font = FontPrimary,
        .reserve_x = 2,
        .reserve_y = 3,
        .buttons = universal_tv_buttons,
        .button_count = COUNT_OF(universal_tv_buttons),
        .icons = universal_tv_icons,
        .icon_count = COUNT_OF(universal_tv_icons),
    },
    {
        .submenu_label = "Projectors",
        .db_filename = EXT_PATH("infrared/assets/projectors.ir"),
        .header_label = "Projectors",
        .header_x = 7,
        .header_y = 11,
        .header_font = FontPrimary,
        .reserve_x = 2,
        .reserve_y = 3,
        .buttons = universal_projector_buttons,
        .button_count = COUNT_OF(universal_projector_buttons),
        .icons = universal_projector_icons,
        .icon_count = COUNT_OF(universal_projector_icons),
    },
    {
        .submenu_label = "Audio",
        .db_filename = EXT_PATH("infrared/assets/audio.ir"),
        .header_label = "Audio",
        .header_x = 18,
        .header_y = 10,
        .header_font = FontPrimary,
        .reserve_x = 2,
        .reserve_y = 4,
        .buttons = universal_audio_buttons,
        .button_count = COUNT_OF(universal_audio_buttons),
        .icons = universal_audio_icons,
        .icon_count = COUNT_OF(universal_audio_icons),
    },
    {
        .submenu_label = "ACs",
        .db_filename = EXT_PATH("infrared/assets/ac.ir"),
        .header_label = "ACs",
        .header_x = 22,
        .header_y = 10,
        .header_font = FontPrimary,
        .reserve_x = 2,
        .reserve_y = 3,
        .buttons = universal_ac_buttons,
        .button_count = COUNT_OF(universal_ac_buttons),
        .icons = universal_ac_icons,
        .icon_count = COUNT_OF(universal_ac_icons),
    },
    {
        .submenu_label = "LEDs",
        .db_filename = EXT_PATH("infrared/assets/leds.ir"),
        .header_label = "LEDs",
        .header_x = 20,
        .header_y = 9,
        .header_font = FontPrimary,
        .reserve_x = 2,
        .reserve_y = 4,
        .buttons = universal_leds_buttons,
        .button_count = COUNT_OF(universal_leds_buttons),
        .icons = universal_leds_icons,
        .icon_count = COUNT_OF(universal_leds_icons),
    },
    {
        .submenu_label = "Fans",
        .db_filename = EXT_PATH("infrared/assets/fans.ir"),
        .header_label = "Fans",
        .header_x = 20,
        .header_y = 11,
        .header_font = FontPrimary,
        .reserve_x = 2,
        .reserve_y = 3,
        .buttons = universal_fan_buttons,
        .button_count = COUNT_OF(universal_fan_buttons),
        .icons = universal_fan_icons,
        .icon_count = COUNT_OF(universal_fan_icons),
    },
    {
        .submenu_label = "Blu-ray/DVDs",
        .db_filename = EXT_PATH("infrared/assets/bluray_dvd.ir"),
        .header_label = "Blu-ray/DVD",
        .header_x = 1,
        .header_y = 11,
        .header_font = FontPrimary,
        .reserve_x = 2,
        .reserve_y = 4,
        .buttons = universal_bluray_buttons,
        .button_count = COUNT_OF(universal_bluray_buttons),
        .icons = universal_bluray_icons,
        .icon_count = COUNT_OF(universal_bluray_icons),
    },
    {
        .submenu_label = "Monitors",
        .db_filename = EXT_PATH("infrared/assets/monitor.ir"),
        .header_label = "Monitors",
        .header_x = 10,
        .header_y = 11,
        .header_font = FontPrimary,
        .reserve_x = 2,
        .reserve_y = 2,
        .buttons = universal_monitor_buttons,
        .button_count = COUNT_OF(universal_monitor_buttons),
        .icons = universal_monitor_icons,
        .icon_count = COUNT_OF(universal_monitor_icons),
    },
    {
        .submenu_label = "Digital Signs",
        .db_filename = EXT_PATH("infrared/assets/digital_sign.ir"),
        .header_label = "Digital Signs",
        .header_x = 1,
        .header_y = 11,
        .header_font = FontPrimary,
        .reserve_x = 2,
        .reserve_y = 2,
        .buttons = universal_digital_sign_buttons,
        .button_count = COUNT_OF(universal_digital_sign_buttons),
        .icons = universal_digital_sign_icons,
        .icon_count = COUNT_OF(universal_digital_sign_icons),
    },
};

size_t infrared_scene_universal_remote_count(void) {
    return COUNT_OF(universal_remotes);
}

const char* infrared_scene_universal_remote_name(size_t index) {
    furi_check(index < COUNT_OF(universal_remotes));
    return universal_remotes[index].submenu_label;
}

#pragma pack(push, 1)
typedef union {
    uint32_t packed_value;
    struct {
        bool is_paused;
        uint8_t padding;
        uint16_t signal_index;
    };
} InfraredSceneState;
#pragma pack(pop)

static void
    infrared_scene_universal_common_item_callback(void* context, uint32_t index, InputType type) {
    InfraredApp* infrared = context;
    if(type == InputTypeShort) {
        uint32_t event = infrared_custom_event_pack(InfraredCustomEventTypeButtonSelected, index);
        view_dispatcher_send_custom_event(infrared->view_dispatcher, event);
    }
}

static void infrared_scene_universal_common_progress_input_callback(
    void* context,
    InfraredProgressViewInput input) {
    InfraredApp* infrared = context;
    uint32_t event = infrared_custom_event_pack(InfraredCustomEventTypePopupInput, input);
    view_dispatcher_send_custom_event(infrared->view_dispatcher, event);
}

static void
    infrared_scene_universal_common_show_popup(InfraredApp* infrared, uint32_t record_count) {
    ViewStack* view_stack = infrared->view_stack;
    InfraredProgressView* progress = infrared->progress;
    infrared_progress_view_set_progress_total(progress, record_count);
    // The view outlives the scene, so a sweep paused before a save must not start paused
    infrared_progress_view_set_paused(progress, false);
    infrared_progress_view_set_input_callback(
        progress, infrared_scene_universal_common_progress_input_callback, infrared);
    view_stack_add_view(view_stack, infrared_progress_view_get_view(progress));
    infrared_play_notification_message(infrared, InfraredNotificationMessageBlinkStartSend);
}

static void infrared_scene_universal_common_hide_popup(InfraredApp* infrared) {
    ViewStack* view_stack = infrared->view_stack;
    InfraredProgressView* progress = infrared->progress;
    view_stack_remove_view(view_stack, infrared_progress_view_get_view(progress));
    infrared_play_notification_message(infrared, InfraredNotificationMessageBlinkStop);
}

static int32_t infrared_scene_universal_common_task_callback(void* context) {
    InfraredApp* infrared = context;
    const InfraredErrorCode error = infrared_brute_force_calculate_messages(infrared->brute_force);
    view_dispatcher_send_custom_event(
        infrared->view_dispatcher,
        infrared_custom_event_pack(InfraredCustomEventTypeTaskFinished, 0));

    return error;
}

static void infrared_scene_universal_common_on_enter(void* context, bool is_returning) {
    InfraredApp* infrared = context;
    view_set_orientation(view_stack_get_view(infrared->view_stack), ViewOrientationVertical);
    view_stack_add_view(infrared->view_stack, button_panel_get_view(infrared->button_panel));

    if(is_returning) {
        view_dispatcher_switch_to_view(infrared->view_dispatcher, InfraredViewStack);
        infrared_scene_universal_common_restore_paused_sweep(infrared);
    } else {
        // Load universal remote data in background
        infrared_blocking_task_start(infrared, infrared_scene_universal_common_task_callback);
    }
}

static void infrared_scene_universal_common_handle_popup_input(
    InfraredApp* infrared,
    InfraredProgressViewInput input) {
    InfraredBruteForce* brute_force = infrared->brute_force;
    SceneManager* scene_manager = infrared->scene_manager;
    uint32_t scene_id = scene_manager_get_current_scene(infrared->scene_manager);
    switch(input) {
    case InfraredProgressViewInputStop: {
        infrared_brute_force_stop(brute_force);
        infrared_scene_universal_common_hide_popup(infrared);
        break;
    }

    case InfraredProgressViewInputPause: {
        infrared_play_notification_message(infrared, InfraredNotificationMessageBlinkStop);
        infrared_progress_view_set_paused(infrared->progress, true);
        InfraredSceneState scene_state = {
            .packed_value = scene_manager_get_scene_state(scene_manager, scene_id)};
        scene_state.is_paused = true;
        if(scene_state.signal_index)
            scene_state.signal_index--; // when running, the state stores the next index
        scene_manager_set_scene_state(scene_manager, scene_id, scene_state.packed_value);
        break;
    }

    case InfraredProgressViewInputResume: {
        infrared_play_notification_message(infrared, InfraredNotificationMessageBlinkStartSend);
        infrared_progress_view_set_paused(infrared->progress, false);
        InfraredSceneState scene_state = {
            .packed_value = scene_manager_get_scene_state(scene_manager, scene_id)};
        scene_state.is_paused = false;
        scene_manager_set_scene_state(scene_manager, scene_id, scene_state.packed_value);
        break;
    }

    case InfraredProgressViewInputNextSignal: {
        InfraredSceneState scene_state = {
            .packed_value = scene_manager_get_scene_state(scene_manager, scene_id)};
        scene_state.signal_index++;
        if(infrared_progress_view_set_progress(infrared->progress, scene_state.signal_index + 1))
            scene_manager_set_scene_state(scene_manager, scene_id, scene_state.packed_value);
        break;
    }

    case InfraredProgressViewInputPreviousSignal: {
        InfraredSceneState scene_state = {
            .packed_value = scene_manager_get_scene_state(scene_manager, scene_id)};
        if(scene_state.signal_index) {
            scene_state.signal_index--;
            if(infrared_progress_view_set_progress(
                   infrared->progress, scene_state.signal_index + 1))
                scene_manager_set_scene_state(scene_manager, scene_id, scene_state.packed_value);
        }
        break;
    }

    case InfraredProgressViewInputSave: {
        InfraredSceneState scene_state = {
            .packed_value = scene_manager_get_scene_state(scene_manager, scene_id)};
        // Copy the signal and its name out before closing the database file handle so the
        // save flow can write to SD without contending with an open library file. Keep the
        // loaded brute force dictionary and paused sweep cursor intact for return.
        if(infrared_brute_force_load_signal(
               brute_force, scene_state.signal_index, infrared->current_signal)) {
            infrared_text_store_set(
                infrared, 1, "%s", infrared_brute_force_get_current_record_name(brute_force));
            infrared->app_state.universal_sweep.signal_index = scene_state.signal_index;
            infrared->app_state.universal_sweep.preserve_brute_force = true;
            infrared_brute_force_stop(brute_force);
            infrared_scene_universal_common_hide_popup(infrared);
            scene_manager_next_scene(scene_manager, InfraredSceneUniversalSave);
        } else {
            infrared_show_error_message(infrared, "Failed to read\nthe signal");
        }
        break;
    }

    case InfraredProgressViewInputSendSingle: {
        InfraredSceneState scene_state = {
            .packed_value = scene_manager_get_scene_state(scene_manager, scene_id)};
        infrared_play_notification_message(infrared, InfraredNotificationMessageBlinkStartSend);
        infrared_brute_force_send(infrared->brute_force, scene_state.signal_index);
        infrared_play_notification_message(infrared, InfraredNotificationMessageBlinkStop);
        break;
    }

    default:
        furi_crash();
    }
}

bool infrared_scene_universal_common_on_event(void* context, SceneManagerEvent event) {
    InfraredApp* infrared = context;
    SceneManager* scene_manager = infrared->scene_manager;
    InfraredBruteForce* brute_force = infrared->brute_force;
    uint32_t scene_id = scene_manager_get_current_scene(infrared->scene_manager);
    bool consumed = false;

    if(infrared_brute_force_is_started(brute_force)) {
        if(event.type == SceneManagerEventTypeTick) {
            InfraredSceneState scene_state = {
                .packed_value = scene_manager_get_scene_state(scene_manager, scene_id)};

            if(!scene_state.is_paused) {
                bool success = infrared_brute_force_send(brute_force, scene_state.signal_index);
                if(success) {
                    success = infrared_progress_view_set_progress(
                        infrared->progress, scene_state.signal_index + 1);
                    scene_state.signal_index++;
                    scene_manager_set_scene_state(
                        scene_manager, scene_id, scene_state.packed_value);
                }
                if(!success) {
                    infrared_brute_force_stop(brute_force);
                    infrared_scene_universal_common_hide_popup(infrared);
                }
                consumed = true;
            }
        } else if(event.type == SceneManagerEventTypeCustom) {
            uint16_t event_type;
            int16_t event_value;
            infrared_custom_event_unpack(event.event, &event_type, &event_value);
            if(event_type == InfraredCustomEventTypePopupInput) {
                infrared_scene_universal_common_handle_popup_input(infrared, event_value);
                consumed = true;
            }
        }
    } else {
        if(event.type == SceneManagerEventTypeBack) {
            scene_manager_previous_scene(scene_manager);
            consumed = true;
        } else if(event.type == SceneManagerEventTypeCustom) {
            uint16_t event_type;
            int16_t event_value;
            infrared_custom_event_unpack(event.event, &event_type, &event_value);

            if(event_type == InfraredCustomEventTypeButtonSelected) {
                uint32_t record_count;
                if(infrared_brute_force_start(brute_force, event_value, &record_count)) {
                    infrared->app_state.universal_sweep.preserve_brute_force = false;
                    infrared->app_state.universal_sweep.button_index = event_value;
                    infrared->app_state.universal_sweep.signal_index = 0;
                    infrared->app_state.universal_sweep.record_count = record_count;
                    scene_manager_set_scene_state(infrared->scene_manager, scene_id, 0);
                    dolphin_deed(DolphinDeedIrSend);
                    infrared_scene_universal_common_show_popup(infrared, record_count);
                } else {
                    scene_manager_next_scene(scene_manager, InfraredSceneErrorDatabases);
                }
            } else if(event_type == InfraredCustomEventTypeTaskFinished) {
                const InfraredErrorCode task_error = infrared_blocking_task_finalize(infrared);

                if(INFRARED_ERROR_PRESENT(task_error)) {
                    scene_manager_next_scene(infrared->scene_manager, InfraredSceneErrorDatabases);
                } else {
                    view_dispatcher_switch_to_view(infrared->view_dispatcher, InfraredViewStack);
                }
            }
            consumed = true;
        }
    }

    return consumed;
}

void infrared_scene_universal_common_return(void* context) {
    InfraredApp* infrared = context;
    SceneManager* scene_manager = infrared->scene_manager;
    static const uint32_t universal_scenes[] = {
        InfraredSceneUniversalRemote,
        InfraredSceneUniversalFromFile,
    };

    // The remote's own scene is re-entered, so tell it why. Only the one on the stack is
    // marked: the others never see the value, as every sweep starts by resetting it.
    for(size_t i = 0; i < COUNT_OF(universal_scenes); i++) {
        if(scene_manager_has_previous_scene(scene_manager, universal_scenes[i])) {
            scene_manager_set_scene_state(
                scene_manager, universal_scenes[i], INFRARED_SCENE_UNIVERSAL_STATE_RETURNING);
            break;
        }
    }

    if(!scene_manager_search_and_switch_to_previous_scene_one_of(
           scene_manager, universal_scenes, COUNT_OF(universal_scenes))) {
        infrared->app_state.universal_sweep.preserve_brute_force = false;
        infrared_brute_force_reset(infrared->brute_force);
        scene_manager_search_and_switch_to_previous_scene(scene_manager, InfraredSceneUniversal);
    }
}

void infrared_scene_universal_common_restore_paused_sweep(void* context) {
    InfraredApp* infrared = context;
    InfraredBruteForce* brute_force = infrared->brute_force;
    SceneManager* scene_manager = infrared->scene_manager;
    InfraredUniversalSweepState* sweep = &infrared->app_state.universal_sweep;
    uint32_t scene_id = scene_manager_get_current_scene(scene_manager);

    sweep->preserve_brute_force = false;

    uint32_t record_count = 0;
    if(infrared_brute_force_start(brute_force, sweep->button_index, &record_count)) {
        uint16_t signal_index = sweep->signal_index;
        if(signal_index >= record_count) {
            signal_index = record_count - 1;
        }
        sweep->record_count = record_count;

        InfraredSceneState scene_state = {
            .is_paused = true,
            .signal_index = signal_index,
        };
        scene_manager_set_scene_state(scene_manager, scene_id, scene_state.packed_value);

        ViewStack* view_stack = infrared->view_stack;
        InfraredProgressView* progress = infrared->progress;
        infrared_progress_view_set_progress_total(progress, record_count);
        infrared_progress_view_set_progress(progress, signal_index + 1);
        infrared_progress_view_set_paused(progress, true);
        infrared_progress_view_set_input_callback(
            progress, infrared_scene_universal_common_progress_input_callback, infrared);
        view_stack_add_view(view_stack, infrared_progress_view_get_view(progress));
    } else {
        scene_manager_next_scene(scene_manager, InfraredSceneErrorDatabases);
    }
}

static void infrared_scene_universal_common_on_exit(void* context) {
    InfraredApp* infrared = context;
    ButtonPanel* button_panel = infrared->button_panel;
    view_stack_remove_view(infrared->view_stack, button_panel_get_view(button_panel));
    if(!infrared->app_state.universal_sweep.preserve_brute_force) {
        infrared_brute_force_reset(infrared->brute_force);
    }
    button_panel_reset(button_panel);
}

void infrared_scene_universal_remote_on_enter(void* context) {
    InfraredApp* infrared = context;
    ButtonPanel* button_panel = infrared->button_panel;
    InfraredBruteForce* brute_force = infrared->brute_force;

    const bool is_returning =
        scene_manager_get_scene_state(infrared->scene_manager, InfraredSceneUniversalRemote) ==
            INFRARED_SCENE_UNIVERSAL_STATE_RETURNING &&
        infrared->app_state.universal_sweep.preserve_brute_force &&
        infrared_brute_force_get_button_count(brute_force) > 0;
    scene_manager_set_scene_state(infrared->scene_manager, InfraredSceneUniversalRemote, 0);

    const uint32_t remote_index =
        scene_manager_get_scene_state(infrared->scene_manager, InfraredSceneUniversal);
    furi_check(remote_index < COUNT_OF(universal_remotes));
    const InfraredUniversalRemoteDesc* remote = &universal_remotes[remote_index];

    if(!is_returning) {
        infrared->app_state.universal_sweep.preserve_brute_force = false;
        infrared_brute_force_set_db_filename(brute_force, remote->db_filename);
    }
    button_panel_reserve(button_panel, remote->reserve_x, remote->reserve_y);

    const bool is_metric = (furi_hal_rtc_get_locale_units() == FuriHalRtcLocaleUnitsMetric);
    for(size_t i = 0; i < remote->button_count; i++) {
        const InfraredUniversalButtonDesc* btn = &remote->buttons[i];
        const Icon* icon = (!is_metric && btn->icon_imperial) ? btn->icon_imperial : btn->icon;
        const Icon* icon_selected = (!is_metric && btn->icon_imperial_selected) ?
                                        btn->icon_imperial_selected :
                                        btn->icon_selected;
        button_panel_add_item(
            button_panel,
            i,
            btn->matrix_x,
            btn->matrix_y,
            btn->x,
            btn->y,
            icon,
            icon_selected,
            infrared_scene_universal_common_item_callback,
            context);
        if(!is_returning) {
            infrared_brute_force_add_record(brute_force, i, btn->record_name);
        }
    }

    for(size_t i = 0; i < remote->icon_count; i++) {
        const InfraredUniversalIconDesc* icon = &remote->icons[i];
        button_panel_add_icon(button_panel, icon->x, icon->y, icon->icon);
    }

    button_panel_add_label(
        button_panel,
        remote->header_x,
        remote->header_y,
        remote->header_font,
        remote->header_label);

    infrared_scene_universal_common_on_enter(context, is_returning);
}

bool infrared_scene_universal_remote_on_event(void* context, SceneManagerEvent event) {
    return infrared_scene_universal_common_on_event(context, event);
}

void infrared_scene_universal_remote_on_exit(void* context) {
    infrared_scene_universal_common_on_exit(context);
}
