#include "../u2f_app_i.h"

#include <stdio.h>
#include <string.h>

enum {
    PinStageInfo = 0,
    PinStageVerifyOld = 1,
    PinStageEnterNew = 2,
    PinStageConfirmNew = 3,
};

enum {
    PinEvtAction = 200,
    PinEvtTextDone = 201,
    PinEvtReset = 202,
};

static void u2f_scene_pin_clear_buffers(U2fApp* app) {
    memset(app->pin_input_buf, 0, sizeof(app->pin_input_buf));
    memset(app->pin_confirm_buf, 0, sizeof(app->pin_confirm_buf));
}

static void u2f_scene_pin_btn_cb(GuiButtonType result, InputType type, void* context) {
    U2fApp* app = context;
    if(result == GuiButtonTypeRight && type == InputTypeShort) {
        view_dispatcher_send_custom_event(app->view_dispatcher, PinEvtAction);
    }
}

static void u2f_scene_pin_reset_btn_cb(GuiButtonType result, InputType type, void* context) {
    U2fApp* app = context;
    if(result == GuiButtonTypeRight && type == InputTypeShort) {
        view_dispatcher_send_custom_event(app->view_dispatcher, PinEvtReset);
    }
}

static void u2f_scene_pin_text_cb(void* context) {
    U2fApp* app = context;
    view_dispatcher_send_custom_event(app->view_dispatcher, PinEvtTextDone);
}

static void u2f_scene_pin_start_text_input(U2fApp* app, const char* header) {
    memset(app->pin_input_buf, 0, sizeof(app->pin_input_buf));
    text_input_reset(app->text_input);
    text_input_set_header_text(app->text_input, header);
    text_input_set_minimum_length(
        app->text_input, fido2_engine_get_min_pin_length(app->fido2_engine));
    text_input_set_result_callback(
        app->text_input, u2f_scene_pin_text_cb, app, app->pin_input_buf, 64, true);
    view_dispatcher_switch_to_view(app->view_dispatcher, U2fAppViewTextInput);
}

static void u2f_scene_pin_start_new_pin_input(U2fApp* app) {
    snprintf(
        app->pin_header_buf,
        sizeof(app->pin_header_buf),
        "Enter new PIN (%u+ chars)",
        (unsigned)fido2_engine_get_min_pin_length(app->fido2_engine));
    u2f_scene_pin_start_text_input(app, app->pin_header_buf);
}

static void u2f_scene_pin_show_info(U2fApp* app, const char* status_line) {
    widget_reset(app->widget);
    char msg[160];
    if(app->fido2_engine && fido2_pin_is_set(&app->fido2_engine->pin)) {
        uint8_t retries = fido2_pin_get_retries(&app->fido2_engine->pin);
        if(retries == 0) {
            bool has_status = status_line && status_line[0] != '\0';
            snprintf(
                msg,
                sizeof(msg),
                "FIDO2 PIN: LOCKED\nRetries left: 0 / %u\n%s%sDelete all passkeys\nto reset PIN.",
                FIDO2_PIN_RETRIES_MAX,
                has_status ? status_line : "",
                has_status ? "\n" : "");
            widget_add_button_element(
                app->widget, GuiButtonTypeRight, "Reset", u2f_scene_pin_reset_btn_cb, app);
        } else {
            snprintf(
                msg,
                sizeof(msg),
                "FIDO2 PIN: Set\nRetries left: %u / %u\n%s",
                (unsigned)retries,
                FIDO2_PIN_RETRIES_MAX,
                status_line ? status_line : "");
            widget_add_button_element(
                app->widget, GuiButtonTypeRight, "Change", u2f_scene_pin_btn_cb, app);
        }
    } else {
        snprintf(
            msg,
            sizeof(msg),
            "FIDO2 PIN: Not set\nMin %u characters.\n%s",
            (unsigned)fido2_engine_get_min_pin_length(app->fido2_engine),
            status_line ? status_line : "");
        widget_add_button_element(
            app->widget, GuiButtonTypeRight, "Set PIN", u2f_scene_pin_btn_cb, app);
    }
    widget_add_text_scroll_element(app->widget, 0, 0, 128, 50, msg);
    view_dispatcher_switch_to_view(app->view_dispatcher, U2fAppViewWidget);
}

void u2f_scene_pin_on_enter(void* context) {
    U2fApp* app = context;
    u2f_scene_pin_clear_buffers(app);
    app->pin_stage = PinStageInfo;
    u2f_scene_pin_show_info(
        app, app->pending_always_uv ? "Set a PIN to enable\nRequire PIN." : "");
}

bool u2f_scene_pin_on_event(void* context, SceneManagerEvent event) {
    U2fApp* app = context;
    if(event.type == SceneManagerEventTypeBack && app->pin_stage != PinStageInfo) {
        u2f_scene_pin_clear_buffers(app);
        text_input_reset(app->text_input);
        app->pin_stage = PinStageInfo;
        u2f_scene_pin_show_info(
            app, app->pending_always_uv ? "Set a PIN to enable\nRequire PIN." : "");
        return true;
    }
    if(event.type == SceneManagerEventTypeCustom) {
        if(event.event == PinEvtReset) {
            u2f_scene_pin_clear_buffers(app);
            app->reset_mode = U2fResetModePasskeys;
            scene_manager_next_scene(app->scene_manager, U2fSceneReset);
            return true;
        } else if(event.event == PinEvtAction) {
            u2f_scene_pin_clear_buffers(app);
            if(app->fido2_engine && fido2_pin_is_set(&app->fido2_engine->pin)) {
                if(fido2_pin_get_retries(&app->fido2_engine->pin) == 0) {
                    u2f_scene_pin_show_info(app, "");
                    return true;
                }
                app->pin_stage = PinStageVerifyOld;
                u2f_scene_pin_start_text_input(app, "Enter current PIN");
            } else {
                app->pin_stage = PinStageEnterNew;
                u2f_scene_pin_start_new_pin_input(app);
            }
            return true;
        } else if(event.event == PinEvtTextDone) {
            if(!app->fido2_engine) return true;
            if(app->pin_stage == PinStageVerifyOld) {
                uint8_t st = fido2_pin_verify_plaintext(
                    &app->fido2_engine->pin, app->fido2_engine->store_dir, app->pin_input_buf);
                u2f_scene_pin_clear_buffers(app);
                if(st == FIDO2_OK) {
                    app->pin_stage = PinStageEnterNew;
                    u2f_scene_pin_start_new_pin_input(app);
                } else {
                    app->pin_stage = PinStageInfo;
                    const char* err_msg = "Wrong PIN!";
                    if(st == FIDO2_ERR_PIN_BLOCKED) {
                        err_msg = "PIN is LOCKED!";
                    } else if(st == FIDO2_ERR_PIN_AUTH_BLOCKED) {
                        err_msg = "Auth blocked!\nReconnect USB to retry";
                    }
                    u2f_scene_pin_show_info(app, err_msg);
                }
            } else if(app->pin_stage == PinStageEnterNew) {
                memset(app->pin_confirm_buf, 0, sizeof(app->pin_confirm_buf));
                strncpy(
                    app->pin_confirm_buf, app->pin_input_buf, sizeof(app->pin_confirm_buf) - 1);
                app->pin_stage = PinStageConfirmNew;
                u2f_scene_pin_start_text_input(app, "Confirm new PIN");
            } else if(app->pin_stage == PinStageConfirmNew) {
                if(strcmp(app->pin_input_buf, app->pin_confirm_buf) != 0) {
                    u2f_scene_pin_clear_buffers(app);
                    app->pin_stage = PinStageEnterNew;
                    u2f_scene_pin_start_text_input(app, "Mismatch! Enter new PIN");
                } else {
                    uint8_t st = fido2_pin_set_plaintext(
                        &app->fido2_engine->pin, app->fido2_engine->store_dir, app->pin_input_buf);
                    u2f_scene_pin_clear_buffers(app);
                    app->pin_stage = PinStageInfo;
                    const char* status = "PIN save failed";
                    if(st == FIDO2_OK) {
                        if(app->pending_always_uv) {
                            bool enabled = fido2_engine_set_always_uv(app->fido2_engine, true);
                            app->pending_always_uv = false;
                            status = enabled ? "PIN saved!\nRequire PIN: ON" : "PIN saved!";
                        } else {
                            status = "PIN saved!";
                        }
                    }
                    u2f_scene_pin_show_info(app, status);
                }
            }
            return true;
        }
    }
    return false;
}

void u2f_scene_pin_on_exit(void* context) {
    U2fApp* app = context;
    app->pending_always_uv = false;
    u2f_scene_pin_clear_buffers(app);
    text_input_reset(app->text_input);
    widget_reset(app->widget);
}
