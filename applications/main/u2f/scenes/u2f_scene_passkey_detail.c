#include "../u2f_app_i.h"

#include <stdio.h>
#include <stdlib.h>

enum {
    PasskeyDetailDelete = 100,
};

static void u2f_scene_passkey_detail_btn_cb(GuiButtonType result, InputType type, void* context) {
    U2fApp* app = context;
    if(result == GuiButtonTypeRight && type == InputTypeShort) {
        view_dispatcher_send_custom_event(app->view_dispatcher, PasskeyDetailDelete);
    }
}

void u2f_scene_passkey_detail_on_enter(void* context) {
    U2fApp* app = context;
    widget_reset(app->widget);

    if(!app->fido2_engine || app->selected_passkey >= app->fido2_engine->store.count) {
        scene_manager_previous_scene(app->scene_manager);
        return;
    }

    Fido2CredentialRecord* rec = malloc(sizeof(Fido2CredentialRecord));
    if(rec &&
       passkey_store_load_by_index(
           &app->fido2_engine->store, app->fido2_engine->store_dir, app->selected_passkey, rec)) {
        char info[400];
        snprintf(
            info,
            sizeof(info),
            "RP: %s\nUser: %s\nType: %s\nProtect: L%u%s",
            rec->rp_id,
            rec->user_name[0] ? rec->user_name : "(none)",
            rec->resident_key ? "Discoverable" : "Non-resident",
            (unsigned)rec->cred_protect,
            rec->hmac_secret ? " +hmac" : "");
        widget_add_text_scroll_element(app->widget, 0, 0, 128, 50, info);
        widget_add_button_element(
            app->widget, GuiButtonTypeRight, "Delete", u2f_scene_passkey_detail_btn_cb, app);
    } else {
        widget_add_string_element(
            app->widget, 64, 24, AlignCenter, AlignCenter, FontSecondary, "Failed to load");
    }
    free(rec);

    view_dispatcher_switch_to_view(app->view_dispatcher, U2fAppViewWidget);
}

bool u2f_scene_passkey_detail_on_event(void* context, SceneManagerEvent event) {
    U2fApp* app = context;
    if(event.type == SceneManagerEventTypeCustom && event.event == PasskeyDetailDelete) {
        if(app->fido2_engine && app->selected_passkey < app->fido2_engine->store.count) {
            passkey_store_delete_by_index(
                &app->fido2_engine->store, app->fido2_engine->store_dir, app->selected_passkey);
        }
        scene_manager_previous_scene(app->scene_manager);
        return true;
    }
    return false;
}

void u2f_scene_passkey_detail_on_exit(void* context) {
    U2fApp* app = context;
    widget_reset(app->widget);
}
