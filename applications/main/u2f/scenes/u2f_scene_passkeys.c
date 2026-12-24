#include "../u2f_app_i.h"

#include <stdio.h>

enum {
    PasskeysEvtSelectBase = 700,
};

static void u2f_scene_passkeys_callback(void* context, uint32_t index) {
    U2fApp* app = context;
    app->selected_passkey = (uint16_t)index;
    view_dispatcher_send_custom_event(app->view_dispatcher, PasskeysEvtSelectBase + index);
}

void u2f_scene_passkeys_on_enter(void* context) {
    U2fApp* app = context;
    submenu_reset(app->submenu);
    submenu_set_header(app->submenu, "Stored Passkeys");

    if(!app->fido2_engine || app->fido2_engine->store.count == 0) {
        submenu_add_item(app->submenu, "(No passkeys stored)", UINT32_MAX, NULL, app);
    } else {
        for(size_t i = 0; i < app->fido2_engine->store.count; i++) {
            const Fido2CredentialIndexEntry* e = &app->fido2_engine->store.entries[i];
            char label[64];
            if(e->user_name[0]) {
                snprintf(label, sizeof(label), "%.22s (%.14s)", e->rp_id, e->user_name);
            } else {
                snprintf(label, sizeof(label), "%.38s", e->rp_id);
            }
            submenu_add_item(app->submenu, label, (uint32_t)i, u2f_scene_passkeys_callback, app);
        }
    }

    view_dispatcher_switch_to_view(app->view_dispatcher, U2fAppViewSubmenu);
}

bool u2f_scene_passkeys_on_event(void* context, SceneManagerEvent event) {
    U2fApp* app = context;
    if(event.type == SceneManagerEventTypeCustom) {
        if(event.event == U2fCustomEventConnect) {
            app->usb_connected = true;
            return true;
        } else if(event.event == U2fCustomEventDisconnect) {
            app->usb_connected = false;
            app->management_unlocked = false;
            return true;
        } else if(
            event.event >= PasskeysEvtSelectBase &&
            event.event < PasskeysEvtSelectBase + FIDO2_MAX_CREDENTIALS) {
            uint16_t idx = (uint16_t)(event.event - PasskeysEvtSelectBase);
            if(app->fido2_engine && idx < app->fido2_engine->store.count) {
                app->selected_passkey = idx;
                scene_manager_next_scene(app->scene_manager, U2fScenePasskeyDetail);
                return true;
            }
        }
    }
    return false;
}

void u2f_scene_passkeys_on_exit(void* context) {
    U2fApp* app = context;
    submenu_reset(app->submenu);
}
