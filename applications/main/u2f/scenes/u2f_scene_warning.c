#include "../u2f_app_i.h"

enum {
    WarningEvtAck = 400,
};

static void u2f_scene_warning_dialog_cb(DialogExResult result, void* context) {
    U2fApp* app = context;
    if(result == DialogExResultRight || result == DialogExResultCenter) {
        view_dispatcher_send_custom_event(app->view_dispatcher, WarningEvtAck);
    }
}

void u2f_scene_warning_on_enter(void* context) {
    U2fApp* app = context;
    dialog_ex_reset(app->dialog);
    dialog_ex_set_header(app->dialog, "Passkey Security", 64, 4, AlignCenter, AlignTop);
    dialog_ex_set_text(
        app->dialog,
        "Keys are bound to this\nFlipper (no export/backup).\nNo secure element: register\na backup key elsewhere.",
        64,
        18,
        AlignCenter,
        AlignTop);
    dialog_ex_set_right_button_text(app->dialog, "OK");
    dialog_ex_set_context(app->dialog, app);
    dialog_ex_set_result_callback(app->dialog, u2f_scene_warning_dialog_cb);
    view_dispatcher_switch_to_view(app->view_dispatcher, U2fAppViewDialog);
}

bool u2f_scene_warning_on_event(void* context, SceneManagerEvent event) {
    U2fApp* app = context;
    if(event.type == SceneManagerEventTypeCustom) {
        if(event.event == WarningEvtAck) {
            if(app->fido2_engine) {
                fido2_engine_mark_warning_seen(app->fido2_engine);
            }
            scene_manager_previous_scene(app->scene_manager);
            return true;
        }
        if(event.event == U2fCustomEventConnect) {
            app->usb_connected = true;
            return true;
        }
        if(event.event == U2fCustomEventDisconnect) {
            app->usb_connected = false;
            app->management_unlocked = false;
            return true;
        }
        if(event.event == U2fCustomEventRegister || event.event == U2fCustomEventAuth ||
           event.event == U2fCustomEventFido2Prompt) {
            if(app->fido2_engine) {
                fido2_engine_mark_warning_seen(app->fido2_engine);
            }
            scene_manager_previous_scene(app->scene_manager);
            return scene_manager_handle_custom_event(app->scene_manager, event.event);
        }
    }
    return false;
}

void u2f_scene_warning_on_exit(void* context) {
    U2fApp* app = context;
    dialog_ex_reset(app->dialog);
}
