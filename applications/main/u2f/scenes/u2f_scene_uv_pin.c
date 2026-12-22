#include "../u2f_app_i.h"

#include <stdio.h>
#include <string.h>

enum {
    UvPinStageInfo = 0,
    UvPinStageVerifyOld = 1,
    UvPinStageVerifyClear = 2,
    UvPinStageEnterNew = 3,
    UvPinStageConfirmNew = 4,
};

enum {
    UvPinEvtSetChange = 300,
    UvPinEvtClear = 301,
    UvPinEvtSubmit = 302,
    UvPinEvtCancel = 303,
    UvPinEvtReset = 304,
};

static void u2f_scene_uv_pin_clear_buffers(U2fApp* app) {
    memset(app->pin_input_buf, 0, sizeof(app->pin_input_buf));
    memset(app->pin_confirm_buf, 0, sizeof(app->pin_confirm_buf));
    u2f_view_clear_uv_seq(app->u2f_view);
}

static void u2f_scene_uv_pin_btn_cb(GuiButtonType result, InputType type, void* context) {
    U2fApp* app = context;
    if(type != InputTypeShort) return;
    if(result == GuiButtonTypeRight) {
        view_dispatcher_send_custom_event(app->view_dispatcher, UvPinEvtSetChange);
    } else if(result == GuiButtonTypeLeft) {
        view_dispatcher_send_custom_event(app->view_dispatcher, UvPinEvtClear);
    }
}

static void u2f_scene_uv_pin_reset_btn_cb(GuiButtonType result, InputType type, void* context) {
    U2fApp* app = context;
    if(result == GuiButtonTypeRight && type == InputTypeShort) {
        view_dispatcher_send_custom_event(app->view_dispatcher, UvPinEvtReset);
    }
}

static void u2f_scene_uv_pin_view_cb(U2fViewAction action, void* context) {
    U2fApp* app = context;
    if(action == U2fViewActionUvSubmit) {
        view_dispatcher_send_custom_event(app->view_dispatcher, UvPinEvtSubmit);
    } else if(action == U2fViewActionBack) {
        view_dispatcher_send_custom_event(app->view_dispatcher, UvPinEvtCancel);
    }
}

static void u2f_scene_uv_pin_show_info(U2fApp* app, const char* status_line) {
    widget_reset(app->widget);
    char msg[160];
    if(app->fido2_engine && fido2_uv_pin_is_set(&app->fido2_engine->pin)) {
        uint8_t retries = fido2_uv_pin_get_retries(&app->fido2_engine->pin);
        if(retries == 0) {
            bool has_status = status_line && status_line[0] != '\0';
            snprintf(
                msg,
                sizeof(msg),
                "Device UV PIN: LOCKED\nRetries left: 0 / %u\n%s%sDelete all passkeys\nto reset PIN.",
                FIDO2_UV_PIN_RETRIES_MAX,
                has_status ? status_line : "",
                has_status ? "\n" : "");
            widget_add_button_element(
                app->widget, GuiButtonTypeRight, "Reset", u2f_scene_uv_pin_reset_btn_cb, app);
        } else {
            snprintf(
                msg,
                sizeof(msg),
                "Device UV PIN: Set\nRetries left: %u / %u\n%s",
                (unsigned)retries,
                FIDO2_UV_PIN_RETRIES_MAX,
                status_line ? status_line : "");
            widget_add_button_element(
                app->widget, GuiButtonTypeLeft, "Clear", u2f_scene_uv_pin_btn_cb, app);
            widget_add_button_element(
                app->widget, GuiButtonTypeRight, "Change", u2f_scene_uv_pin_btn_cb, app);
        }
    } else {
        snprintf(
            msg,
            sizeof(msg),
            "Device UV PIN: Not set\n4-8 D-pad/OK presses.\n%s",
            status_line ? status_line : "");
        widget_add_button_element(
            app->widget, GuiButtonTypeRight, "Set PIN", u2f_scene_uv_pin_btn_cb, app);
    }
    widget_add_text_scroll_element(app->widget, 0, 0, 128, 50, msg);
    view_dispatcher_switch_to_view(app->view_dispatcher, U2fAppViewWidget);
}

static void u2f_scene_uv_pin_start_entry(
    U2fApp* app,
    const char* title,
    const char* subtitle,
    uint8_t retries,
    bool retry_warning) {
    u2f_view_set_action_callback(app->u2f_view, u2f_scene_uv_pin_view_cb, app);
    u2f_view_set_uv_prompt(app->u2f_view, title, subtitle, retries, retry_warning, "Cancel");
    view_dispatcher_switch_to_view(app->view_dispatcher, U2fAppViewMain);
}

void u2f_scene_uv_pin_on_enter(void* context) {
    U2fApp* app = context;
    u2f_scene_uv_pin_clear_buffers(app);
    app->pin_stage = UvPinStageInfo;
    u2f_scene_uv_pin_show_info(app, "");
}

bool u2f_scene_uv_pin_on_event(void* context, SceneManagerEvent event) {
    U2fApp* app = context;
    if(event.type == SceneManagerEventTypeBack && app->pin_stage != UvPinStageInfo) {
        u2f_scene_uv_pin_clear_buffers(app);
        app->pin_stage = UvPinStageInfo;
        u2f_scene_uv_pin_show_info(app, "");
        return true;
    }
    if(event.type == SceneManagerEventTypeCustom) {
        if(event.event == UvPinEvtReset) {
            u2f_scene_uv_pin_clear_buffers(app);
            app->reset_mode = U2fResetModePasskeys;
            scene_manager_next_scene(app->scene_manager, U2fSceneReset);
            return true;
        } else if(event.event == UvPinEvtSetChange && app->fido2_engine) {
            u2f_scene_uv_pin_clear_buffers(app);
            if(fido2_uv_pin_is_set(&app->fido2_engine->pin)) {
                uint8_t retries = fido2_uv_pin_get_retries(&app->fido2_engine->pin);
                if(retries == 0) {
                    u2f_scene_uv_pin_show_info(app, "");
                    return true;
                }
                app->pin_stage = UvPinStageVerifyOld;
                u2f_scene_uv_pin_start_entry(
                    app, "Current Device PIN", "Hold OK to submit", retries, false);
            } else {
                app->pin_stage = UvPinStageEnterNew;
                u2f_scene_uv_pin_start_entry(
                    app, "New Device PIN", "4-8 keys, Hold OK", FIDO2_UV_PIN_RETRIES_MAX, false);
            }
            return true;
        } else if(event.event == UvPinEvtClear && app->fido2_engine) {
            u2f_scene_uv_pin_clear_buffers(app);
            if(fido2_uv_pin_is_set(&app->fido2_engine->pin)) {
                uint8_t retries = fido2_uv_pin_get_retries(&app->fido2_engine->pin);
                if(retries == 0) {
                    u2f_scene_uv_pin_show_info(app, "");
                    return true;
                }
                app->pin_stage = UvPinStageVerifyClear;
                u2f_scene_uv_pin_start_entry(
                    app, "Verify Device PIN", "Hold OK to clear", retries, false);
            }
            return true;
        } else if(event.event == UvPinEvtCancel) {
            u2f_scene_uv_pin_clear_buffers(app);
            app->pin_stage = UvPinStageInfo;
            u2f_scene_uv_pin_show_info(app, "");
            return true;
        } else if(event.event == UvPinEvtSubmit && app->fido2_engine) {
            memset(app->pin_input_buf, 0, sizeof(app->pin_input_buf));
            u2f_view_get_uv_seq(app->u2f_view, app->pin_input_buf, sizeof(app->pin_input_buf));
            if(app->pin_stage == UvPinStageVerifyOld || app->pin_stage == UvPinStageVerifyClear) {
                uint8_t st = fido2_uv_pin_verify(
                    &app->fido2_engine->pin, app->fido2_engine->store_dir, app->pin_input_buf);
                u2f_scene_uv_pin_clear_buffers(app);
                if(st == FIDO2_OK) {
                    if(app->pin_stage == UvPinStageVerifyClear) {
                        bool cleared = fido2_uv_pin_clear(
                            &app->fido2_engine->pin, app->fido2_engine->store_dir);
                        app->pin_stage = UvPinStageInfo;
                        if(!cleared) {
                            u2f_scene_uv_pin_show_info(app, "Clear failed");
                        } else if(
                            !fido2_pin_is_set(&app->fido2_engine->pin) &&
                            fido2_engine_get_always_uv(app->fido2_engine)) {
                            fido2_engine_set_always_uv(app->fido2_engine, false);
                            u2f_scene_uv_pin_show_info(
                                app, "Device PIN cleared.\nRequire PIN: OFF");
                        } else {
                            u2f_scene_uv_pin_show_info(app, "Device PIN cleared");
                        }
                    } else {
                        app->pin_stage = UvPinStageEnterNew;
                        u2f_scene_uv_pin_start_entry(
                            app,
                            "New Device PIN",
                            "4-8 keys, Hold OK",
                            FIDO2_UV_PIN_RETRIES_MAX,
                            false);
                    }
                } else {
                    app->pin_stage = UvPinStageInfo;
                    u2f_scene_uv_pin_show_info(
                        app, st == FIDO2_ERR_UV_BLOCKED ? "Device PIN LOCKED!" : "Wrong PIN!");
                }
            } else if(app->pin_stage == UvPinStageEnterNew) {
                memset(app->pin_confirm_buf, 0, sizeof(app->pin_confirm_buf));
                strncpy(
                    app->pin_confirm_buf, app->pin_input_buf, sizeof(app->pin_confirm_buf) - 1);
                memset(app->pin_input_buf, 0, sizeof(app->pin_input_buf));
                app->pin_stage = UvPinStageConfirmNew;
                u2f_scene_uv_pin_start_entry(
                    app,
                    "Confirm Device PIN",
                    "Re-enter, Hold OK",
                    FIDO2_UV_PIN_RETRIES_MAX,
                    false);
            } else if(app->pin_stage == UvPinStageConfirmNew) {
                if(strcmp(app->pin_input_buf, app->pin_confirm_buf) != 0) {
                    u2f_scene_uv_pin_clear_buffers(app);
                    app->pin_stage = UvPinStageEnterNew;
                    u2f_scene_uv_pin_start_entry(
                        app,
                        "New Device PIN",
                        "PINs didn't match!",
                        FIDO2_UV_PIN_RETRIES_MAX,
                        false);
                } else {
                    uint8_t st = fido2_uv_pin_set(
                        &app->fido2_engine->pin, app->fido2_engine->store_dir, app->pin_input_buf);
                    u2f_scene_uv_pin_clear_buffers(app);
                    app->pin_stage = UvPinStageInfo;
                    u2f_scene_uv_pin_show_info(
                        app, st == FIDO2_OK ? "Device PIN saved!" : "Save failed");
                }
            }
            return true;
        }
    }
    return false;
}

void u2f_scene_uv_pin_on_exit(void* context) {
    U2fApp* app = context;
    u2f_scene_uv_pin_clear_buffers(app);
    widget_reset(app->widget);
}
