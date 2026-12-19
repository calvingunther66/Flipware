#include "../u2f_app_i.h"

#include <stdio.h>

enum {
    PasskeyDeleteEvtConfirm = 400,
    PasskeyDeleteEvtCancel = 401,
};

static void u2f_scene_passkey_delete_dialog_cb(DialogExResult result, void* context) {
    U2fApp* app = context;
    if(result == DialogExResultRight) {
        view_dispatcher_send_custom_event(app->view_dispatcher, PasskeyDeleteEvtConfirm);
    } else {
        view_dispatcher_send_custom_event(app->view_dispatcher, PasskeyDeleteEvtCancel);
    }
}

static void u2f_scene_passkey_delete_return_to_list(U2fApp* app) {
    if(!scene_manager_search_and_switch_to_previous_scene(app->scene_manager, U2fScenePasskeys)) {
        scene_manager_previous_scene(app->scene_manager);
    }
}

void u2f_scene_passkey_delete_on_enter(void* context) {
    U2fApp* app = context;

    if(!app->fido2_engine || app->selected_passkey >= app->fido2_engine->store.count) {
        u2f_scene_passkey_delete_return_to_list(app);
        return;
    }

    const Fido2CredentialIndexEntry* entry =
        &app->fido2_engine->store.entries[app->selected_passkey];
    char body[64];
    snprintf(
        body,
        sizeof(body),
        "%.22s\n%.22s",
        entry->rp_id,
        entry->user_name[0] ? entry->user_name : "(none)");

    dialog_ex_reset(app->dialog);
    dialog_ex_set_header(app->dialog, "Delete passkey?", 64, 4, AlignCenter, AlignTop);
    dialog_ex_set_text(app->dialog, body, 64, 22, AlignCenter, AlignTop);
    dialog_ex_set_left_button_text(app->dialog, "Cancel");
    dialog_ex_set_right_button_text(app->dialog, "Delete");
    dialog_ex_set_context(app->dialog, app);
    dialog_ex_set_result_callback(app->dialog, u2f_scene_passkey_delete_dialog_cb);
    view_dispatcher_switch_to_view(app->view_dispatcher, U2fAppViewDialog);
}

bool u2f_scene_passkey_delete_on_event(void* context, SceneManagerEvent event) {
    U2fApp* app = context;

    if(event.type == SceneManagerEventTypeBack) {
        scene_manager_previous_scene(app->scene_manager);
        return true;
    }

    if(event.type == SceneManagerEventTypeCustom) {
        if(event.event == PasskeyDeleteEvtCancel) {
            scene_manager_previous_scene(app->scene_manager);
            return true;
        } else if(event.event == PasskeyDeleteEvtConfirm) {
            if(app->fido2_engine && app->selected_passkey < app->fido2_engine->store.count) {
                if(passkey_store_delete_by_index(
                       &app->fido2_engine->store,
                       app->fido2_engine->store_dir,
                       app->selected_passkey)) {
                    notification_message(app->notifications, &sequence_success);
                } else {
                    notification_message(app->notifications, &sequence_error);
                }
            }
            u2f_scene_passkey_delete_return_to_list(app);
            return true;
        }
    }

    return false;
}

void u2f_scene_passkey_delete_on_exit(void* context) {
    U2fApp* app = context;
    dialog_ex_reset(app->dialog);
}
