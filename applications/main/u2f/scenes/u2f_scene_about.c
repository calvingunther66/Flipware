#include "../u2f_app_i.h"

void u2f_scene_about_on_enter(void* context) {
    U2fApp* app = context;
    widget_reset(app->widget);
    widget_add_text_scroll_element(
        app->widget,
        0,
        0,
        128,
        64,
        "Flipware U2F & Passkeys\n"
        "FIDO2/CTAP2.0 + U2F_V2\n"
        "AAGUID:\n"
        "464c5057-3246-4944-\n"
        "4f32-303030303031\n\n"
        "Security note:\n"
        "Passkeys are sealed to this\n"
        "Flipper's enclave and cannot\n"
        "be exported. CTAP reset is\n"
        "only allowed within 10s of\n"
        "USB connect with OK press.\n\n"
        "CTAP2 engine adapted from\n"
        "ZeroFIDO (GPL-3.0).");
    view_dispatcher_switch_to_view(app->view_dispatcher, U2fAppViewWidget);
}

bool u2f_scene_about_on_event(void* context, SceneManagerEvent event) {
    UNUSED(context);
    UNUSED(event);
    return false;
}

void u2f_scene_about_on_exit(void* context) {
    U2fApp* app = context;
    widget_reset(app->widget);
}
