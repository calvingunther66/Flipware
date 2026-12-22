#include <stdio.h>
#include <gui/scene_manager.h>

#include "../desktop_settings_app.h"
#include "desktop_settings_scene.h"
#include "../desktop_settings_custom_event.h"

static void desktop_settings_scene_enrolled_hosts_submenu_callback(void* context, uint32_t index) {
    DesktopSettingsApp* app = context;
    view_dispatcher_send_custom_event(app->view_dispatcher, index);
}

static const char* desktop_settings_scene_enrolled_hosts_error_item(HostAuthStatus status) {
    switch(status) {
    case HostAuthStatusIntegrity:
        return "Error: Integrity check";
    case HostAuthStatusRollback:
        return "Error: Key rollback";
    case HostAuthStatusEnclave:
        return "Error: Enclave busy";
    default:
        return "Error: Read failed";
    }
}

static const char* desktop_settings_scene_enrolled_hosts_error_detail(HostAuthStatus status) {
    switch(status) {
    case HostAuthStatusIntegrity:
        return "Key file failed integrity\ncheck. Use Forget All\nto clear and re-enroll.";
    case HostAuthStatusRollback:
        return "Key file is outdated\n(rollback check failed).\nUse Forget All to reset.";
    case HostAuthStatusEnclave:
        return "Security enclave is not\nready. Try again or use\nForget All to reset.";
    default:
        return "Could not read key file.\nTry again or use\nForget All to reset.";
    }
}

static bool desktop_settings_scene_enrolled_hosts_populate(DesktopSettingsApp* app) {
    app->enrolled_hosts_count = 0;
    app->enrolled_hosts_status =
        host_auth_list_hosts(app->enrolled_hosts, HOST_AUTH_MAX_HOSTS, &app->enrolled_hosts_count);

    if(app->enrolled_hosts_status == HostAuthStatusMissing ||
       (app->enrolled_hosts_status == HostAuthStatusOk && app->enrolled_hosts_count == 0)) {
        return false;
    }

    Submenu* submenu = app->submenu;
    submenu_reset(submenu);
    submenu_set_header(submenu, "Enrolled Computers");

    if(app->enrolled_hosts_status == HostAuthStatusOk) {
        for(size_t i = 0; i < app->enrolled_hosts_count; i++) {
            submenu_add_item(
                submenu,
                app->enrolled_hosts[i].label,
                i,
                desktop_settings_scene_enrolled_hosts_submenu_callback,
                app);
        }
    } else {
        submenu_add_item(
            submenu,
            desktop_settings_scene_enrolled_hosts_error_item(app->enrolled_hosts_status),
            DesktopSettingsCustomEventHostLoadError,
            desktop_settings_scene_enrolled_hosts_submenu_callback,
            app);
    }

    submenu_add_item(
        submenu,
        "Forget All Computers",
        DesktopSettingsCustomEventForgetAllHosts,
        desktop_settings_scene_enrolled_hosts_submenu_callback,
        app);

    return true;
}

static void desktop_settings_scene_enrolled_hosts_show_notice(
    DesktopSettingsApp* app,
    const char* header,
    const char* text) {
    DialogMessage* message = dialog_message_alloc();
    dialog_message_set_header(message, header, 64, 0, AlignCenter, AlignTop);
    dialog_message_set_text(message, text, 64, 34, AlignCenter, AlignCenter);
    dialog_message_set_buttons(message, NULL, "OK", NULL);
    dialog_message_show(app->dialogs, message);
    dialog_message_free(message);
}

void desktop_settings_scene_enrolled_hosts_on_enter(void* context) {
    DesktopSettingsApp* app = context;
    if(!desktop_settings_scene_enrolled_hosts_populate(app)) {
        scene_manager_previous_scene(app->scene_manager);
        return;
    }
    view_dispatcher_switch_to_view(app->view_dispatcher, DesktopSettingsAppViewMenu);
}

bool desktop_settings_scene_enrolled_hosts_on_event(void* context, SceneManagerEvent event) {
    DesktopSettingsApp* app = context;
    bool consumed = false;

    if(event.type == SceneManagerEventTypeCustom) {
        if(event.event == DesktopSettingsCustomEventHostLoadError) {
            desktop_settings_scene_enrolled_hosts_show_notice(
                app,
                "Key File Error",
                desktop_settings_scene_enrolled_hosts_error_detail(app->enrolled_hosts_status));
            consumed = true;
        } else if(event.event == DesktopSettingsCustomEventForgetAllHosts) {
            DialogMessage* message = dialog_message_alloc();
            dialog_message_set_header(message, "Forget Computers?", 64, 0, AlignCenter, AlignTop);
            dialog_message_set_text(
                message,
                "Computers you enrolled\nwill no longer be able\nto unlock this Flipper.",
                64,
                34,
                AlignCenter,
                AlignCenter);
            dialog_message_set_buttons(message, "Cancel", NULL, "Forget");
            bool confirmed = dialog_message_show(app->dialogs, message) ==
                             DialogMessageButtonRight;
            dialog_message_free(message);
            if(confirmed) {
                // Also invalidates copies in updater backups
                if(!host_auth_forget_all()) {
                    desktop_settings_scene_enrolled_hosts_show_notice(
                        app,
                        "Forget Failed",
                        "Could not remove key file.\nCheck storage and try\nagain.");
                }
                if(!desktop_settings_scene_enrolled_hosts_populate(app)) {
                    scene_manager_previous_scene(app->scene_manager);
                }
            }
            consumed = true;
        } else if(
            app->enrolled_hosts_status == HostAuthStatusOk &&
            event.event < app->enrolled_hosts_count) {
            const HostAuthHostInfo* host = &app->enrolled_hosts[event.event];
            const uint8_t* fp = host->fp;
            char body[96];
            snprintf(
                body,
                sizeof(body),
                "%s\n%02x%02x-%02x%02x-%02x%02x-%02x%02x\n%s",
                host->label,
                fp[0],
                fp[1],
                fp[2],
                fp[3],
                fp[4],
                fp[5],
                fp[6],
                fp[7],
                host->require_uv ? "Biometry/PIN unlock" : "Touch unlock");

            DialogMessage* message = dialog_message_alloc();
            dialog_message_set_header(message, "Revoke Computer?", 64, 0, AlignCenter, AlignTop);
            dialog_message_set_text(message, body, 64, 32, AlignCenter, AlignCenter);
            dialog_message_set_buttons(message, "Cancel", NULL, "Revoke");
            bool confirmed = dialog_message_show(app->dialogs, message) ==
                             DialogMessageButtonRight;
            dialog_message_free(message);

            if(confirmed) {
                HostAuthStatus res = host_auth_revoke_host(host->fp);
                if(res != HostAuthStatusOk && res != HostAuthStatusMissing &&
                   res != HostAuthStatusNotFound) {
                    desktop_settings_scene_enrolled_hosts_show_notice(
                        app,
                        "Revoke Failed",
                        desktop_settings_scene_enrolled_hosts_error_detail(res));
                }
                if(!desktop_settings_scene_enrolled_hosts_populate(app)) {
                    scene_manager_previous_scene(app->scene_manager);
                }
            }
            consumed = true;
        }
    }

    return consumed;
}

void desktop_settings_scene_enrolled_hosts_on_exit(void* context) {
    DesktopSettingsApp* app = context;
    submenu_reset(app->submenu);
}
