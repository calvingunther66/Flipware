#include "../u2f_app_i.h"

enum {
    ResetEvtConfirm = 300,
    ResetEvtCancel = 301,
};

static void u2f_scene_reset_dialog_cb(DialogExResult result, void* context) {
    U2fApp* app = context;
    if(result == DialogExResultRight) {
        view_dispatcher_send_custom_event(app->view_dispatcher, ResetEvtConfirm);
    } else {
        view_dispatcher_send_custom_event(app->view_dispatcher, ResetEvtCancel);
    }
}

static void u2f_scene_reset_render(U2fApp* app) {
    dialog_ex_reset(app->dialog);
    if(app->reset_mode == U2fResetModePasskeys) {
        if(app->reset_confirm_step == 0) {
            dialog_ex_set_header(
                app->dialog, "Delete all passkeys?", 64, 4, AlignCenter, AlignTop);
            dialog_ex_set_text(
                app->dialog,
                "Erases all passkeys & PIN.\nLegacy U2F key is kept.",
                64,
                22,
                AlignCenter,
                AlignTop);
            dialog_ex_set_left_button_text(app->dialog, "Cancel");
            dialog_ex_set_right_button_text(app->dialog, "Continue");
        } else {
            dialog_ex_set_header(app->dialog, "Are you sure?", 64, 4, AlignCenter, AlignTop);
            dialog_ex_set_text(
                app->dialog,
                "This cannot be undone.\nAll passkeys will be lost.",
                64,
                22,
                AlignCenter,
                AlignTop);
            dialog_ex_set_left_button_text(app->dialog, "Cancel");
            dialog_ex_set_right_button_text(app->dialog, "Delete");
        }
    } else {
        dialog_ex_set_header(app->dialog, "Reset legacy U2F key?", 64, 4, AlignCenter, AlignTop);
        dialog_ex_set_text(
            app->dialog,
            "Breaks existing U2F logins.\nPasskeys & PIN are kept.",
            64,
            22,
            AlignCenter,
            AlignTop);
        dialog_ex_set_left_button_text(app->dialog, "Cancel");
        dialog_ex_set_right_button_text(app->dialog, "Reset");
    }
    dialog_ex_set_context(app->dialog, app);
    dialog_ex_set_result_callback(app->dialog, u2f_scene_reset_dialog_cb);
    view_dispatcher_switch_to_view(app->view_dispatcher, U2fAppViewDialog);
}

void u2f_scene_reset_on_enter(void* context) {
    U2fApp* app = context;
    app->reset_confirm_step = 0;
    u2f_scene_reset_render(app);
}

bool u2f_scene_reset_on_event(void* context, SceneManagerEvent event) {
    U2fApp* app = context;
    if(event.type == SceneManagerEventTypeCustom) {
        if(event.event == ResetEvtCancel) {
            scene_manager_previous_scene(app->scene_manager);
            return true;
        } else if(event.event == ResetEvtConfirm) {
            if(app->reset_mode == U2fResetModePasskeys) {
                if(app->reset_confirm_step == 0) {
                    app->reset_confirm_step = 1;
                    u2f_scene_reset_render(app);
                    return true;
                }
                if(app->fido2_engine) {
                    fido2_engine_wipe_and_reset(app->fido2_engine);
                }
                app->management_unlocked = false;
            } else {
                if(app->u2f_instance) {
                    u2f_reset_legacy_key(app->u2f_instance);
                }
            }
            notification_message(app->notifications, &sequence_success);
            if(app->error == U2fAppErrorRollback) {
                app->error = U2fAppErrorNoFiles;
                scene_manager_next_scene(app->scene_manager, U2fSceneMain);
            } else {
                scene_manager_previous_scene(app->scene_manager);
            }
            return true;
        }
    }
    return false;
}

void u2f_scene_reset_on_exit(void* context) {
    U2fApp* app = context;
    dialog_ex_reset(app->dialog);
}
