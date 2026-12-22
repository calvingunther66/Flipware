#include "../u2f_app_i.h"

#include <stdio.h>
#include <string.h>

enum {
    PinGateEvtTextDone = 500,
    PinGateEvtRetry = 501,
    PinGateEvtReset = 502,
};

static void u2f_scene_pin_gate_clear_buffer(U2fApp* app) {
    memset(app->pin_input_buf, 0, sizeof(app->pin_input_buf));
}

static void u2f_scene_pin_gate_text_cb(void* context) {
    U2fApp* app = context;
    view_dispatcher_send_custom_event(app->view_dispatcher, PinGateEvtTextDone);
}

static void u2f_scene_pin_gate_retry_btn_cb(GuiButtonType result, InputType type, void* context) {
    U2fApp* app = context;
    if(result == GuiButtonTypeRight && type == InputTypeShort) {
        view_dispatcher_send_custom_event(app->view_dispatcher, PinGateEvtRetry);
    }
}

static void u2f_scene_pin_gate_reset_btn_cb(GuiButtonType result, InputType type, void* context) {
    U2fApp* app = context;
    if(result == GuiButtonTypeRight && type == InputTypeShort) {
        view_dispatcher_send_custom_event(app->view_dispatcher, PinGateEvtReset);
    }
}

static void u2f_scene_pin_gate_start_input(U2fApp* app) {
    u2f_scene_pin_gate_clear_buffer(app);
    text_input_reset(app->text_input);
    text_input_set_header_text(app->text_input, "Enter FIDO2 PIN");
    // The current PIN may predate a minimum length that a host raised later
    text_input_set_minimum_length(app->text_input, FIDO2_MIN_PIN_LENGTH);
    text_input_set_result_callback(
        app->text_input, u2f_scene_pin_gate_text_cb, app, app->pin_input_buf, 64, true);
    view_dispatcher_switch_to_view(app->view_dispatcher, U2fAppViewTextInput);
}

static void u2f_scene_pin_gate_show_status(U2fApp* app, uint8_t status) {
    widget_reset(app->widget);
    char msg[160];
    uint8_t retries = app->fido2_engine ? fido2_pin_get_retries(&app->fido2_engine->pin) : 0;

    if(status == FIDO2_ERR_PIN_BLOCKED || retries == 0) {
        snprintf(
            msg,
            sizeof(msg),
            "FIDO2 PIN: LOCKED\nRetries left: 0 / %u\nDelete all passkeys\nto reset PIN.",
            FIDO2_PIN_RETRIES_MAX);
        widget_add_button_element(
            app->widget, GuiButtonTypeRight, "Reset", u2f_scene_pin_gate_reset_btn_cb, app);
    } else if(status == FIDO2_ERR_PIN_AUTH_BLOCKED) {
        snprintf(
            msg,
            sizeof(msg),
            "Auth blocked!\nReconnect USB to retry.\nRetries left: %u / %u",
            (unsigned)retries,
            FIDO2_PIN_RETRIES_MAX);
    } else if(status == FIDO2_ERR_PIN_INVALID) {
        snprintf(
            msg,
            sizeof(msg),
            "Wrong PIN!\nRetries left: %u / %u\nEnter FIDO2 PIN to unlock.",
            (unsigned)retries,
            FIDO2_PIN_RETRIES_MAX);
        widget_add_button_element(
            app->widget, GuiButtonTypeRight, "Retry", u2f_scene_pin_gate_retry_btn_cb, app);
    } else {
        snprintf(
            msg,
            sizeof(msg),
            "PIN check failed.\nRetries left: %u / %u",
            (unsigned)retries,
            FIDO2_PIN_RETRIES_MAX);
        widget_add_button_element(
            app->widget, GuiButtonTypeRight, "Retry", u2f_scene_pin_gate_retry_btn_cb, app);
    }

    widget_add_text_scroll_element(app->widget, 0, 0, 128, 50, msg);
    view_dispatcher_switch_to_view(app->view_dispatcher, U2fAppViewWidget);
}

void u2f_scene_pin_gate_on_enter(void* context) {
    U2fApp* app = context;
    u2f_scene_pin_gate_clear_buffer(app);

    if(!app->fido2_engine || !fido2_pin_is_set(&app->fido2_engine->pin)) {
        scene_manager_previous_scene(app->scene_manager);
        return;
    }

    if(fido2_pin_get_retries(&app->fido2_engine->pin) == 0) {
        u2f_scene_pin_gate_show_status(app, FIDO2_ERR_PIN_BLOCKED);
        return;
    }

    if(app->fido2_engine->pin.auth_blocked) {
        u2f_scene_pin_gate_show_status(app, FIDO2_ERR_PIN_AUTH_BLOCKED);
        return;
    }

    u2f_scene_pin_gate_start_input(app);
}

bool u2f_scene_pin_gate_on_event(void* context, SceneManagerEvent event) {
    U2fApp* app = context;
    if(event.type == SceneManagerEventTypeCustom) {
        if(event.event == PinGateEvtTextDone) {
            if(!app->fido2_engine) {
                u2f_scene_pin_gate_clear_buffer(app);
                scene_manager_previous_scene(app->scene_manager);
                return true;
            }
            uint8_t st = fido2_pin_verify_plaintext(
                &app->fido2_engine->pin, app->fido2_engine->store_dir, app->pin_input_buf);
            u2f_scene_pin_gate_clear_buffer(app);
            if(st == FIDO2_OK) {
                U2fScene target = app->pin_gate_target;
                app->management_unlocked = true;
                scene_manager_previous_scene(app->scene_manager);
                scene_manager_next_scene(app->scene_manager, target);
            } else if(st == FIDO2_ERR_PIN_NOT_SET) {
                scene_manager_previous_scene(app->scene_manager);
            } else {
                u2f_scene_pin_gate_show_status(app, st);
            }
            return true;
        } else if(event.event == PinGateEvtRetry) {
            if(!app->fido2_engine || !fido2_pin_is_set(&app->fido2_engine->pin)) {
                scene_manager_previous_scene(app->scene_manager);
            } else if(fido2_pin_get_retries(&app->fido2_engine->pin) == 0) {
                u2f_scene_pin_gate_show_status(app, FIDO2_ERR_PIN_BLOCKED);
            } else if(app->fido2_engine->pin.auth_blocked) {
                u2f_scene_pin_gate_show_status(app, FIDO2_ERR_PIN_AUTH_BLOCKED);
            } else {
                u2f_scene_pin_gate_start_input(app);
            }
            return true;
        } else if(event.event == PinGateEvtReset) {
            u2f_scene_pin_gate_clear_buffer(app);
            if(app->fido2_engine && fido2_pin_get_retries(&app->fido2_engine->pin) == 0) {
                app->reset_mode = U2fResetModePasskeys;
                scene_manager_previous_scene(app->scene_manager);
                scene_manager_next_scene(app->scene_manager, U2fSceneReset);
            }
            return true;
        } else if(event.event == U2fCustomEventDisconnect) {
            app->usb_connected = false;
            app->management_unlocked = false;
            return true;
        } else if(event.event == U2fCustomEventConnect) {
            app->usb_connected = true;
            return true;
        }
    }
    return false;
}

void u2f_scene_pin_gate_on_exit(void* context) {
    U2fApp* app = context;
    u2f_scene_pin_gate_clear_buffer(app);
    text_input_reset(app->text_input);
    widget_reset(app->widget);
}
