#include "../u2f_app_i.h"

#include <stdio.h>
#include <string.h>

enum {
    PinStageInfo = 0,
    PinStageVerifyOld = 1,
    PinStageEnterNew = 2,
};

enum {
    PinEvtAction = 200,
    PinEvtTextDone = 201,
};

static void u2f_scene_pin_btn_cb(GuiButtonType result, InputType type, void* context) {
    U2fApp* app = context;
    if(result == GuiButtonTypeRight && type == InputTypeShort) {
        view_dispatcher_send_custom_event(app->view_dispatcher, PinEvtAction);
    }
}

static void u2f_scene_pin_text_cb(void* context) {
    U2fApp* app = context;
    view_dispatcher_send_custom_event(app->view_dispatcher, PinEvtTextDone);
}

static void u2f_scene_pin_show_info(U2fApp* app, const char* status_line) {
    widget_reset(app->widget);
    char msg[160];
    if(app->fido2_engine && fido2_pin_is_set(&app->fido2_engine->pin)) {
        snprintf(
            msg,
            sizeof(msg),
            "FIDO2 PIN: Set\nRetries left: %u / %u\n%s",
            (unsigned)fido2_pin_get_retries(&app->fido2_engine->pin),
            FIDO2_PIN_RETRIES_MAX,
            status_line ? status_line : "");
        widget_add_button_element(
            app->widget, GuiButtonTypeRight, "Change", u2f_scene_pin_btn_cb, app);
    } else {
        snprintf(
            msg,
            sizeof(msg),
            "FIDO2 PIN: Not set\nMin 4 characters.\n%s",
            status_line ? status_line : "");
        widget_add_button_element(
            app->widget, GuiButtonTypeRight, "Set PIN", u2f_scene_pin_btn_cb, app);
    }
    widget_add_text_scroll_element(app->widget, 0, 0, 128, 50, msg);
    view_dispatcher_switch_to_view(app->view_dispatcher, U2fAppViewWidget);
}

void u2f_scene_pin_on_enter(void* context) {
    U2fApp* app = context;
    app->pin_stage = PinStageInfo;
    u2f_scene_pin_show_info(app, "");
}

bool u2f_scene_pin_on_event(void* context, SceneManagerEvent event) {
    U2fApp* app = context;
    if(event.type == SceneManagerEventTypeCustom) {
        if(event.event == PinEvtAction) {
            memset(app->pin_input_buf, 0, sizeof(app->pin_input_buf));
            text_input_reset(app->text_input);
            if(app->fido2_engine && fido2_pin_is_set(&app->fido2_engine->pin)) {
                app->pin_stage = PinStageVerifyOld;
                text_input_set_header_text(app->text_input, "Enter current PIN");
            } else {
                app->pin_stage = PinStageEnterNew;
                text_input_set_header_text(app->text_input, "Enter new PIN (4+ chars)");
            }
            text_input_set_minimum_length(
                app->text_input, fido2_engine_get_min_pin_length(app->fido2_engine));
            text_input_set_result_callback(
                app->text_input, u2f_scene_pin_text_cb, app, app->pin_input_buf, 64, true);
            view_dispatcher_switch_to_view(app->view_dispatcher, U2fAppViewTextInput);
            return true;
        } else if(event.event == PinEvtTextDone) {
            if(!app->fido2_engine) return true;
            if(app->pin_stage == PinStageVerifyOld) {
                uint8_t st = fido2_pin_verify_plaintext(
                    &app->fido2_engine->pin, app->fido2_engine->store_dir, app->pin_input_buf);
                memset(app->pin_input_buf, 0, sizeof(app->pin_input_buf));
                if(st == FIDO2_OK) {
                    app->pin_stage = PinStageEnterNew;
                    text_input_reset(app->text_input);
                    text_input_set_header_text(app->text_input, "Enter new PIN (4+ chars)");
                    text_input_set_minimum_length(
                        app->text_input, fido2_engine_get_min_pin_length(app->fido2_engine));
                    text_input_set_result_callback(
                        app->text_input, u2f_scene_pin_text_cb, app, app->pin_input_buf, 64, true);
                    view_dispatcher_switch_to_view(app->view_dispatcher, U2fAppViewTextInput);
                } else {
                    app->pin_stage = PinStageInfo;
                    u2f_scene_pin_show_info(app, "Wrong PIN!");
                }
            } else if(app->pin_stage == PinStageEnterNew) {
                uint8_t st = fido2_pin_set_plaintext(
                    &app->fido2_engine->pin, app->fido2_engine->store_dir, app->pin_input_buf);
                memset(app->pin_input_buf, 0, sizeof(app->pin_input_buf));
                app->pin_stage = PinStageInfo;
                u2f_scene_pin_show_info(app, st == FIDO2_OK ? "PIN saved!" : "PIN save failed");
            }
            return true;
        }
    }
    return false;
}

void u2f_scene_pin_on_exit(void* context) {
    U2fApp* app = context;
    memset(app->pin_input_buf, 0, sizeof(app->pin_input_buf));
    text_input_reset(app->text_input);
    widget_reset(app->widget);
}
