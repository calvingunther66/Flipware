#include "../u2f_app_i.h"

#include <string.h>

enum {
    PasskeySearchEvtDone = 600,
};

static void u2f_scene_passkey_search_text_cb(void* context) {
    U2fApp* app = context;
    view_dispatcher_send_custom_event(app->view_dispatcher, PasskeySearchEvtDone);
}

void u2f_scene_passkey_search_on_enter(void* context) {
    U2fApp* app = context;

    memset(app->passkey_search_input, 0, sizeof(app->passkey_search_input));
    strncpy(
        app->passkey_search_input,
        app->passkey_search_query,
        sizeof(app->passkey_search_input) - 1);

    text_input_reset(app->text_input);
    text_input_set_header_text(app->text_input, "Search passkeys");
    text_input_set_minimum_length(app->text_input, 0);
    text_input_set_result_callback(
        app->text_input,
        u2f_scene_passkey_search_text_cb,
        app,
        app->passkey_search_input,
        sizeof(app->passkey_search_input),
        true);
    view_dispatcher_switch_to_view(app->view_dispatcher, U2fAppViewTextInput);
}

bool u2f_scene_passkey_search_on_event(void* context, SceneManagerEvent event) {
    U2fApp* app = context;
    if(event.type == SceneManagerEventTypeCustom && event.event == PasskeySearchEvtDone) {
        memset(app->passkey_search_query, 0, sizeof(app->passkey_search_query));
        strncpy(
            app->passkey_search_query,
            app->passkey_search_input,
            sizeof(app->passkey_search_query) - 1);
        scene_manager_previous_scene(app->scene_manager);
        return true;
    }
    return false;
}

void u2f_scene_passkey_search_on_exit(void* context) {
    U2fApp* app = context;
    memset(app->passkey_search_input, 0, sizeof(app->passkey_search_input));
    text_input_reset(app->text_input);
}
