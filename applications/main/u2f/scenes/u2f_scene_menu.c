#include "../u2f_app_i.h"

#include <stdio.h>

enum {
    MenuPasskeys = 0,
    MenuPin,
    MenuUvPin,
    MenuAlwaysUv,
    MenuDeletePasskeys,
    MenuResetLegacyU2f,
    MenuAbout,
};

enum {
    MenuEvtBase = 600,
    MenuEvtPasskeys = MenuEvtBase + MenuPasskeys,
    MenuEvtPin = MenuEvtBase + MenuPin,
    MenuEvtUvPin = MenuEvtBase + MenuUvPin,
    MenuEvtAlwaysUv = MenuEvtBase + MenuAlwaysUv,
    MenuEvtDeletePasskeys = MenuEvtBase + MenuDeletePasskeys,
    MenuEvtResetLegacyU2f = MenuEvtBase + MenuResetLegacyU2f,
    MenuEvtAbout = MenuEvtBase + MenuAbout,
};

static void u2f_scene_menu_callback(void* context, uint32_t index) {
    U2fApp* app = context;
    view_dispatcher_send_custom_event(app->view_dispatcher, MenuEvtBase + index);
}

void u2f_scene_menu_on_enter(void* context) {
    U2fApp* app = context;
    app->passkey_search_query[0] = '\0';
    submenu_reset(app->submenu);
    submenu_set_header(app->submenu, "U2F & Passkeys");

    char pk_label[32];
    size_t pk_count = app->fido2_engine ? app->fido2_engine->store.count : 0;
    snprintf(
        pk_label, sizeof(pk_label), "Passkeys (%u/%u)", (unsigned)pk_count, FIDO2_MAX_CREDENTIALS);
    submenu_add_item(app->submenu, pk_label, MenuPasskeys, u2f_scene_menu_callback, app);

    char pin_label[32];
    if(app->fido2_engine && fido2_pin_is_set(&app->fido2_engine->pin)) {
        uint8_t retries = fido2_pin_get_retries(&app->fido2_engine->pin);
        if(retries == 0) {
            snprintf(pin_label, sizeof(pin_label), "PIN (LOCKED OUT)");
        } else {
            snprintf(pin_label, sizeof(pin_label), "PIN (%u retries)", (unsigned)retries);
        }
    } else {
        snprintf(pin_label, sizeof(pin_label), "PIN (Not set)");
    }
    submenu_add_item(app->submenu, pin_label, MenuPin, u2f_scene_menu_callback, app);

    char uv_label[32];
    if(app->fido2_engine && fido2_uv_pin_is_set(&app->fido2_engine->pin)) {
        uint8_t uv_retries = fido2_uv_pin_get_retries(&app->fido2_engine->pin);
        if(uv_retries == 0) {
            snprintf(uv_label, sizeof(uv_label), "Device PIN (LOCKED)");
        } else {
            snprintf(uv_label, sizeof(uv_label), "Device PIN (%u left)", (unsigned)uv_retries);
        }
    } else {
        snprintf(uv_label, sizeof(uv_label), "Device PIN (Not set)");
    }
    submenu_add_item(app->submenu, uv_label, MenuUvPin, u2f_scene_menu_callback, app);

    bool always_uv = app->fido2_engine && fido2_engine_get_always_uv(app->fido2_engine);
    submenu_add_item(
        app->submenu,
        always_uv ? "Require PIN: ON" : "Require PIN: OFF",
        MenuAlwaysUv,
        u2f_scene_menu_callback,
        app);

    submenu_add_item(
        app->submenu, "Delete all passkeys", MenuDeletePasskeys, u2f_scene_menu_callback, app);
    submenu_add_item(
        app->submenu, "Reset legacy U2F key", MenuResetLegacyU2f, u2f_scene_menu_callback, app);
    submenu_add_item(app->submenu, "About", MenuAbout, u2f_scene_menu_callback, app);

    submenu_set_selected_item(
        app->submenu, scene_manager_get_scene_state(app->scene_manager, U2fSceneMenu));
    view_dispatcher_switch_to_view(app->view_dispatcher, U2fAppViewSubmenu);
    if(app->fido2_engine && !fido2_engine_get_warning_seen(app->fido2_engine)) {
        scene_manager_next_scene(app->scene_manager, U2fSceneWarning);
    }
}

static bool u2f_scene_menu_needs_pin_gate(const U2fApp* app) {
    return app->fido2_engine && fido2_pin_is_set(&app->fido2_engine->pin) &&
           !app->management_unlocked;
}

bool u2f_scene_menu_on_event(void* context, SceneManagerEvent event) {
    U2fApp* app = context;
    if(event.type == SceneManagerEventTypeCustom) {
        switch(event.event) {
        case MenuEvtPasskeys:
            scene_manager_set_scene_state(app->scene_manager, U2fSceneMenu, MenuPasskeys);
            if(u2f_scene_menu_needs_pin_gate(app)) {
                app->pin_gate_target = U2fScenePasskeys;
                scene_manager_next_scene(app->scene_manager, U2fScenePinGate);
            } else {
                scene_manager_next_scene(app->scene_manager, U2fScenePasskeys);
            }
            return true;
        case MenuEvtPin:
            scene_manager_set_scene_state(app->scene_manager, U2fSceneMenu, MenuPin);
            scene_manager_next_scene(app->scene_manager, U2fScenePin);
            return true;
        case MenuEvtUvPin:
            scene_manager_set_scene_state(app->scene_manager, U2fSceneMenu, MenuUvPin);
            scene_manager_next_scene(app->scene_manager, U2fSceneUvPin);
            return true;
        case MenuEvtAlwaysUv:
            scene_manager_set_scene_state(app->scene_manager, U2fSceneMenu, MenuAlwaysUv);
            if(app->fido2_engine) {
                bool always_uv = fido2_engine_get_always_uv(app->fido2_engine);
                bool has_pin = fido2_pin_is_set(&app->fido2_engine->pin) ||
                               fido2_uv_pin_is_set(&app->fido2_engine->pin);
                if(!always_uv && !has_pin) {
                    app->pending_always_uv = true;
                    scene_manager_next_scene(app->scene_manager, U2fScenePin);
                    return true;
                }
                fido2_engine_set_always_uv(app->fido2_engine, !always_uv);
                submenu_change_item_label(
                    app->submenu,
                    MenuAlwaysUv,
                    fido2_engine_get_always_uv(app->fido2_engine) ? "Require PIN: ON" :
                                                                    "Require PIN: OFF");
            }
            return true;
        case MenuEvtDeletePasskeys:
            scene_manager_set_scene_state(app->scene_manager, U2fSceneMenu, MenuDeletePasskeys);
            app->reset_mode = U2fResetModePasskeys;
            if(u2f_scene_menu_needs_pin_gate(app)) {
                app->pin_gate_target = U2fSceneReset;
                scene_manager_next_scene(app->scene_manager, U2fScenePinGate);
            } else {
                scene_manager_next_scene(app->scene_manager, U2fSceneReset);
            }
            return true;
        case MenuEvtResetLegacyU2f:
            scene_manager_set_scene_state(app->scene_manager, U2fSceneMenu, MenuResetLegacyU2f);
            app->reset_mode = U2fResetModeLegacyKey;
            scene_manager_next_scene(app->scene_manager, U2fSceneReset);
            return true;
        case MenuEvtAbout:
            scene_manager_set_scene_state(app->scene_manager, U2fSceneMenu, MenuAbout);
            scene_manager_next_scene(app->scene_manager, U2fSceneAbout);
            return true;
        case U2fCustomEventConnect:
            app->usb_connected = true;
            return true;
        case U2fCustomEventDisconnect:
            app->usb_connected = false;
            app->management_unlocked = false;
            return true;
        default:
            break;
        }
    }
    return false;
}

void u2f_scene_menu_on_exit(void* context) {
    U2fApp* app = context;
    submenu_reset(app->submenu);
}
