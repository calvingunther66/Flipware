#include "../lfrfid_i.h"
#include "../t5577_clear.h"
#include <bit_lib.h>

typedef struct {
    LfRfid* app;
    FuriThread* thread;
    volatile bool running;
    volatile uint32_t current;
    volatile uint32_t total;
    volatile bool is_custom;
    T5577ClearInfo info;
    char progress_buf[32];
} LfRfidClearT5577State;

static LfRfidClearT5577State* clear_t5577_state = NULL;

static void lfrfid_clear_t5577_progress_cb(
    uint32_t current,
    uint32_t total,
    bool is_custom,
    void* context) {
    LfRfidClearT5577State* state = context;
    state->current = current;
    state->total = total;
    state->is_custom = is_custom;
    view_dispatcher_send_custom_event(state->app->view_dispatcher, LfRfidEventT5577ClearProgress);
}

static int32_t lfrfid_clear_t5577_worker(void* context) {
    LfRfidClearT5577State* state = context;
    LfRfid* app = state->app;

    uint32_t custom_pass = (uint32_t)bit_lib_bytes_to_num_be(app->password, 4);
    T5577ClearResult res = t5577_clear_password_run(
        &state->running,
        custom_pass,
        NULL,
        NULL,
        lfrfid_clear_t5577_progress_cb,
        state,
        &state->info);

    if(state->running) {
        if(res == T5577ClearResultSuccess || res == T5577ClearResultAlreadyClear) {
            view_dispatcher_send_custom_event(app->view_dispatcher, LfRfidEventT5577ClearOK);
        } else {
            view_dispatcher_send_custom_event(app->view_dispatcher, LfRfidEventT5577ClearError);
        }
    }

    return 0;
}

void lfrfid_scene_clear_t5577_on_enter(void* context) {
    LfRfid* app = context;
    Popup* popup = app->popup;

    clear_t5577_state = calloc(1, sizeof(LfRfidClearT5577State));
    clear_t5577_state->app = app;
    clear_t5577_state->running = true;
    snprintf(
        clear_t5577_state->progress_buf,
        sizeof(clear_t5577_state->progress_buf),
        "Checking tag...");

    popup_set_header(popup, "Removing\npassword", 90, 26, AlignCenter, AlignCenter);
    popup_set_icon(popup, 0, 3, &I_RFIDDolphinSend_97x61);
    popup_set_text(popup, clear_t5577_state->progress_buf, 90, 52, AlignCenter, AlignCenter);

    view_dispatcher_switch_to_view(app->view_dispatcher, LfRfidViewPopup);
    notification_message(app->notifications, &sequence_blink_start_magenta);

    clear_t5577_state->thread =
        furi_thread_alloc_ex("T5577Clear", 2048, lfrfid_clear_t5577_worker, clear_t5577_state);
    furi_thread_start(clear_t5577_state->thread);
}

bool lfrfid_scene_clear_t5577_on_event(void* context, SceneManagerEvent event) {
    LfRfid* app = context;
    Popup* popup = app->popup;
    bool consumed = false;

    if(event.type == SceneManagerEventTypeCustom) {
        if(event.event == LfRfidEventT5577ClearProgress && clear_t5577_state) {
            if(clear_t5577_state->is_custom) {
                snprintf(
                    clear_t5577_state->progress_buf,
                    sizeof(clear_t5577_state->progress_buf),
                    "Custom password");
            } else {
                snprintf(
                    clear_t5577_state->progress_buf,
                    sizeof(clear_t5577_state->progress_buf),
                    "Pass %lu of %lu",
                    (unsigned long)clear_t5577_state->current,
                    (unsigned long)clear_t5577_state->total);
            }
            popup_set_text(
                popup, clear_t5577_state->progress_buf, 90, 52, AlignCenter, AlignCenter);
            consumed = true;
        } else if(event.event == LfRfidEventT5577ClearOK) {
            notification_message(app->notifications, &sequence_blink_stop);
            notification_message(app->notifications, &sequence_success);
            notification_message_block(app->notifications, &sequence_set_green_255);

            popup_reset(popup);
            popup_set_header(popup, "Success!", 75, 10, AlignLeft, AlignTop);
            popup_set_icon(popup, 0, 9, &I_DolphinSuccess_91x55);
            if(clear_t5577_state && clear_t5577_state->info.result == T5577ClearResultSuccess) {
                snprintf(
                    clear_t5577_state->progress_buf,
                    sizeof(clear_t5577_state->progress_buf),
                    "Pass:\n%08lX",
                    (unsigned long)clear_t5577_state->info.matched_password);
                popup_set_text(
                    popup, clear_t5577_state->progress_buf, 75, 26, AlignLeft, AlignTop);
            } else if(
                clear_t5577_state &&
                clear_t5577_state->info.result == T5577ClearResultAlreadyClear) {
                popup_set_text(popup, "No password", 75, 26, AlignLeft, AlignTop);
            }
            popup_set_context(popup, app);
            popup_set_callback(popup, lfrfid_popup_timeout_callback);
            popup_set_timeout(popup, 2000);
            popup_enable_timeout(popup);
            consumed = true;
        } else if(event.event == LfRfidEventT5577ClearError) {
            notification_message(app->notifications, &sequence_blink_stop);
            notification_message(app->notifications, &sequence_error);
            notification_message(app->notifications, &sequence_blink_start_red);

            popup_reset(popup);
            popup_set_icon(popup, 83, 22, &I_WarningDolphinFlip_45x42);
            popup_set_header(popup, "Clear Failed", 64, 3, AlignCenter, AlignTop);
            popup_set_text(popup, "No tag found or\nunknown password", 3, 17, AlignLeft, AlignTop);
            consumed = true;
        } else if(event.event == LfRfidEventPopupClosed) {
            scene_manager_search_and_switch_to_previous_scene(
                app->scene_manager, LfRfidSceneExtraActions);
            consumed = true;
        }
    } else if(event.type == SceneManagerEventTypeBack) {
        if(clear_t5577_state) {
            clear_t5577_state->running = false;
        }
        scene_manager_search_and_switch_to_previous_scene(
            app->scene_manager, LfRfidSceneExtraActions);
        consumed = true;
    }

    return consumed;
}

void lfrfid_scene_clear_t5577_on_exit(void* context) {
    LfRfid* app = context;

    if(clear_t5577_state) {
        clear_t5577_state->running = false;
        furi_thread_join(clear_t5577_state->thread);
        furi_thread_free(clear_t5577_state->thread);
        free(clear_t5577_state);
        clear_t5577_state = NULL;
    }

    notification_message(app->notifications, &sequence_blink_stop);
    notification_message_block(app->notifications, &sequence_reset_green);
    popup_reset(app->popup);
}
