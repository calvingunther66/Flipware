#include "../u2f_app_i.h"
#include "../views/u2f_view.h"
#include <dolphin/dolphin.h>
#include <furi_hal.h>

#define U2F_REQUEST_TIMEOUT 500
#define U2F_SUCCESS_TIMEOUT 3000

static void u2f_scene_main_action_callback(U2fViewAction action, void* context) {
    furi_assert(context);
    U2fApp* app = context;
    if(action == U2fViewActionOk) {
        view_dispatcher_send_custom_event(app->view_dispatcher, U2fCustomEventConfirm);
    } else if(action == U2fViewActionBack) {
        view_dispatcher_send_custom_event(app->view_dispatcher, U2fCustomEventDeny);
    } else if(action == U2fViewActionMenu) {
        view_dispatcher_send_custom_event(app->view_dispatcher, U2fCustomEventOpenMenu);
    } else if(action == U2fViewActionUvSubmit) {
        view_dispatcher_send_custom_event(app->view_dispatcher, U2fCustomEventFido2UvSubmit);
    }
}

static void u2f_scene_main_timer_callback(void* context) {
    furi_assert(context);
    U2fApp* app = context;
    view_dispatcher_send_custom_event(app->view_dispatcher, U2fCustomEventTimeout);
}

bool u2f_scene_main_on_event(void* context, SceneManagerEvent event) {
    furi_assert(context);
    U2fApp* app = context;
    bool consumed = false;

    if(event.type == SceneManagerEventTypeCustom) {
        if(event.event == U2fCustomEventConnect) {
            app->usb_connected = true;
            furi_timer_stop(app->timer);
            u2f_view_set_state(app->u2f_view, U2fMsgIdle);
        } else if(event.event == U2fCustomEventDisconnect) {
            app->usb_connected = false;
            app->management_unlocked = false;
            furi_timer_stop(app->timer);
            app->event_cur = U2fCustomEventNone;
            u2f_view_set_state(app->u2f_view, U2fMsgNotConnected);
        } else if((event.event == U2fCustomEventRegister) || (event.event == U2fCustomEventAuth)) {
            furi_timer_start(app->timer, U2F_REQUEST_TIMEOUT);
            if(app->event_cur == U2fCustomEventNone) {
                app->event_cur = event.event;
                if(event.event == U2fCustomEventRegister)
                    u2f_view_set_state(app->u2f_view, U2fMsgRegister);
                else
                    u2f_view_set_state(app->u2f_view, U2fMsgAuth);
                notification_message(app->notifications, &sequence_display_backlight_on);
                notification_message(app->notifications, &sequence_single_vibro);
            }
            notification_message(app->notifications, &sequence_blink_magenta_10);
        } else if(event.event == U2fCustomEventWink) {
            notification_message(app->notifications, &sequence_blink_magenta_10);
        } else if(
            event.event == U2fCustomEventAuthSuccess ||
            event.event == U2fCustomEventFido2Success) {
            app->event_cur = U2fCustomEventNone;
            u2f_view_set_state(app->u2f_view, U2fMsgSuccess);
            furi_timer_start(app->timer, U2F_SUCCESS_TIMEOUT);
            notification_message_block(app->notifications, &sequence_set_green_255);
            dolphin_deed(DolphinDeedU2fAuthorized);
        } else if(event.event == U2fCustomEventTimeout) {
            notification_message_block(app->notifications, &sequence_reset_rgb);
            app->event_cur = U2fCustomEventNone;
            u2f_view_set_state(
                app->u2f_view, app->usb_connected ? U2fMsgIdle : U2fMsgNotConnected);
        } else if(event.event == U2fCustomEventConfirm) {
            if(app->fido2_prompt_active) {
                furi_event_flag_set(app->prompt_flags, U2F_PROMPT_FLAG_APPROVE);
            } else if(app->event_cur != U2fCustomEventNone && app->u2f_instance) {
                u2f_confirm_user_present(app->u2f_instance);
            }
        } else if(event.event == U2fCustomEventDeny) {
            if(app->fido2_prompt_active) {
                furi_event_flag_set(app->prompt_flags, U2F_PROMPT_FLAG_DENY);
            }
        } else if(event.event == U2fCustomEventFido2UvSubmit) {
            if(app->fido2_prompt_active) {
                u2f_view_get_uv_seq(app->u2f_view, app->uv_prompt_seq, sizeof(app->uv_prompt_seq));
                furi_event_flag_set(app->prompt_flags, U2F_PROMPT_FLAG_APPROVE);
            }
        } else if(event.event == U2fCustomEventFido2UvPrompt) {
            furi_timer_stop(app->timer);
            u2f_view_set_uv_prompt(
                app->u2f_view,
                "Enter Device PIN",
                app->fido2_prompt_rp,
                app->uv_prompt_retries,
                app->uv_prompt_retry_warning,
                "Deny");
            notification_message(app->notifications, &sequence_display_backlight_on);
            notification_message(app->notifications, &sequence_single_vibro);
            notification_message(app->notifications, &sequence_blink_magenta_10);
            view_dispatcher_switch_to_view(app->view_dispatcher, U2fAppViewMain);
        } else if(event.event == U2fCustomEventFido2Prompt) {
            furi_timer_stop(app->timer);
            u2f_view_set_prompt_info(
                app->u2f_view, app->fido2_prompt_rp, app->fido2_prompt_account);
            U2fViewMsg msg = U2fMsgFido2Select;
            if(app->fido2_prompt_type == Fido2PromptMakeCredential)
                msg = U2fMsgFido2Create;
            else if(app->fido2_prompt_type == Fido2PromptGetAssertion)
                msg = U2fMsgFido2SignIn;
            else if(app->fido2_prompt_type == Fido2PromptReset)
                msg = U2fMsgFido2Reset;
            u2f_view_set_state(app->u2f_view, msg);
            notification_message(app->notifications, &sequence_display_backlight_on);
            notification_message(app->notifications, &sequence_single_vibro);
            notification_message(app->notifications, &sequence_blink_magenta_10);
            view_dispatcher_switch_to_view(app->view_dispatcher, U2fAppViewMain);
        } else if(event.event == U2fCustomEventFido2PromptEnd) {
            notification_message_block(app->notifications, &sequence_reset_rgb);
            u2f_view_set_state(
                app->u2f_view, app->usb_connected ? U2fMsgIdle : U2fMsgNotConnected);
        } else if(event.event == U2fCustomEventOpenMenu) {
            scene_manager_next_scene(app->scene_manager, U2fSceneMenu);
        } else if(event.event == U2fCustomEventFido2Locked) {
            notification_message(app->notifications, &sequence_set_red_255);
            u2f_view_set_state(app->u2f_view, U2fMsgLocked);
            furi_timer_start(app->timer, U2F_SUCCESS_TIMEOUT);
        } else if(event.event == U2fCustomEventDataError) {
            notification_message(app->notifications, &sequence_set_red_255);
            furi_timer_stop(app->timer);
            u2f_view_set_state(app->u2f_view, U2fMsgError);
        }
        consumed = true;
    }

    return consumed;
}

void u2f_scene_main_on_enter(void* context) {
    U2fApp* app = context;

    app->management_unlocked = false;
    app->timer = furi_timer_alloc(u2f_scene_main_timer_callback, FuriTimerTypeOnce, app);

    if(app->u2f_ready) {
        u2f_view_set_action_callback(app->u2f_view, u2f_scene_main_action_callback, app);
        u2f_view_set_state(app->u2f_view, app->usb_connected ? U2fMsgIdle : U2fMsgNotConnected);
    } else {
        u2f_view_set_state(app->u2f_view, U2fMsgError);
    }

    view_dispatcher_switch_to_view(app->view_dispatcher, U2fAppViewMain);
}

void u2f_scene_main_on_exit(void* context) {
    U2fApp* app = context;
    notification_message_block(app->notifications, &sequence_reset_rgb);
    furi_timer_stop(app->timer);
    furi_timer_free(app->timer);
}
