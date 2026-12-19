// Host regression test for single-passkey deletion confirmation:
// verifies that U2fScenePasskeyDetail routes Right ("Delete") to U2fScenePasskeyDelete
// instead of deleting immediately, that Cancel and hardware Back abort without deletion,
// that Confirm deletes the passkey, plays sequence_success, and returns to U2fScenePasskeys,
// and that failed deletions and out-of-bounds indices are handled safely.

#include "u2f_scene_passkey_detail.c"
#include "u2f_scene_passkey_delete.c"

struct Widget {
    unsigned reset_count;
    bool has_right_button;
    char right_button_text[32];
    ButtonCallback right_button_cb;
    void* right_button_ctx;
    char scroll_text[512];
};

struct DialogEx {
    unsigned reset_count;
    char header[64];
    char text[128];
    char left_button[32];
    char right_button[32];
    void* context;
    DialogExResultCallback callback;
};

struct ViewDispatcher {
    U2fApp* app;
    uint32_t current_view;
    unsigned switch_count;
};

#define SCENE_STACK_MAX 16

struct SceneManager {
    U2fApp* app;
    uint32_t stack[SCENE_STACK_MAX];
    size_t depth;
    unsigned next_calls;
    unsigned prev_calls;
    unsigned search_prev_calls;
};

struct NotificationApp {
    unsigned success_count;
    unsigned error_count;
    unsigned other_count;
};

const NotificationSequence sequence_success = {.name = "success"};
const NotificationSequence sequence_error = {.name = "error"};

static struct {
    bool load_should_succeed;
    bool delete_should_succeed;
    unsigned delete_calls;
    size_t last_deleted_index;
} g_store_mock;

static void dispatch_scene_on_enter(U2fApp* app, uint32_t scene_id) {
    if(scene_id == U2fScenePasskeyDetail) {
        u2f_scene_passkey_detail_on_enter(app);
    } else if(scene_id == U2fScenePasskeyDelete) {
        u2f_scene_passkey_delete_on_enter(app);
    }
}

static bool dispatch_scene_on_event(U2fApp* app, uint32_t scene_id, SceneManagerEvent event) {
    if(scene_id == U2fScenePasskeyDetail) {
        return u2f_scene_passkey_detail_on_event(app, event);
    } else if(scene_id == U2fScenePasskeyDelete) {
        return u2f_scene_passkey_delete_on_event(app, event);
    }
    return false;
}

static void dispatch_scene_on_exit(U2fApp* app, uint32_t scene_id) {
    if(scene_id == U2fScenePasskeyDetail) {
        u2f_scene_passkey_detail_on_exit(app);
    } else if(scene_id == U2fScenePasskeyDelete) {
        u2f_scene_passkey_delete_on_exit(app);
    }
}

void widget_reset(Widget* widget) {
    widget->reset_count++;
    widget->has_right_button = false;
    widget->right_button_text[0] = '\0';
    widget->right_button_cb = NULL;
    widget->right_button_ctx = NULL;
    widget->scroll_text[0] = '\0';
}

void widget_add_text_scroll_element(
    Widget* widget,
    uint8_t x,
    uint8_t y,
    uint8_t width,
    uint8_t height,
    const char* text) {
    UNUSED(x);
    UNUSED(y);
    UNUSED(width);
    UNUSED(height);
    snprintf(widget->scroll_text, sizeof(widget->scroll_text), "%s", text ? text : "");
}

void widget_add_button_element(
    Widget* widget,
    GuiButtonType button_type,
    const char* text,
    ButtonCallback callback,
    void* context) {
    if(button_type == GuiButtonTypeRight) {
        widget->has_right_button = true;
        snprintf(
            widget->right_button_text, sizeof(widget->right_button_text), "%s", text ? text : "");
        widget->right_button_cb = callback;
        widget->right_button_ctx = context;
    }
}

void widget_add_string_element(
    Widget* widget,
    uint8_t x,
    uint8_t y,
    Align horizontal,
    Align vertical,
    Font font,
    const char* text) {
    UNUSED(widget);
    UNUSED(x);
    UNUSED(y);
    UNUSED(horizontal);
    UNUSED(vertical);
    UNUSED(font);
    UNUSED(text);
}

void dialog_ex_reset(DialogEx* dialog) {
    dialog->reset_count++;
    dialog->header[0] = '\0';
    dialog->text[0] = '\0';
    dialog->left_button[0] = '\0';
    dialog->right_button[0] = '\0';
    dialog->context = NULL;
    dialog->callback = NULL;
}

void dialog_ex_set_header(
    DialogEx* dialog,
    const char* text,
    uint8_t x,
    uint8_t y,
    Align horizontal,
    Align vertical) {
    UNUSED(x);
    UNUSED(y);
    UNUSED(horizontal);
    UNUSED(vertical);
    snprintf(dialog->header, sizeof(dialog->header), "%s", text ? text : "");
}

void dialog_ex_set_text(
    DialogEx* dialog,
    const char* text,
    uint8_t x,
    uint8_t y,
    Align horizontal,
    Align vertical) {
    UNUSED(x);
    UNUSED(y);
    UNUSED(horizontal);
    UNUSED(vertical);
    snprintf(dialog->text, sizeof(dialog->text), "%s", text ? text : "");
}

void dialog_ex_set_left_button_text(DialogEx* dialog, const char* text) {
    snprintf(dialog->left_button, sizeof(dialog->left_button), "%s", text ? text : "");
}

void dialog_ex_set_right_button_text(DialogEx* dialog, const char* text) {
    snprintf(dialog->right_button, sizeof(dialog->right_button), "%s", text ? text : "");
}

void dialog_ex_set_context(DialogEx* dialog, void* context) {
    dialog->context = context;
}

void dialog_ex_set_result_callback(DialogEx* dialog, DialogExResultCallback callback) {
    dialog->callback = callback;
}

void view_dispatcher_send_custom_event(ViewDispatcher* view_dispatcher, uint32_t event) {
    scene_manager_handle_custom_event(view_dispatcher->app->scene_manager, event);
}

void view_dispatcher_switch_to_view(ViewDispatcher* view_dispatcher, uint32_t view_id) {
    view_dispatcher->current_view = view_id;
    view_dispatcher->switch_count++;
}

bool scene_manager_handle_custom_event(SceneManager* sm, uint32_t custom_event) {
    if(sm->depth == 0) return false;
    SceneManagerEvent event = {
        .type = SceneManagerEventTypeCustom,
        .event = custom_event,
    };
    return dispatch_scene_on_event(sm->app, sm->stack[sm->depth - 1], event);
}

bool scene_manager_handle_back_event(SceneManager* sm) {
    if(sm->depth == 0) return false;
    SceneManagerEvent event = {
        .type = SceneManagerEventTypeBack,
        .event = 0,
    };
    bool consumed = dispatch_scene_on_event(sm->app, sm->stack[sm->depth - 1], event);
    if(!consumed) {
        consumed = scene_manager_previous_scene(sm);
    }
    return consumed;
}

void scene_manager_next_scene(SceneManager* sm, uint32_t next_scene_id) {
    sm->next_calls++;
    if(sm->depth > 0) {
        dispatch_scene_on_exit(sm->app, sm->stack[sm->depth - 1]);
    }
    assert(sm->depth < SCENE_STACK_MAX);
    sm->stack[sm->depth++] = next_scene_id;
    dispatch_scene_on_enter(sm->app, next_scene_id);
}

bool scene_manager_previous_scene(SceneManager* sm) {
    sm->prev_calls++;
    if(sm->depth == 0) return false;
    uint32_t cur = sm->stack[--sm->depth];
    dispatch_scene_on_exit(sm->app, cur);
    if(sm->depth == 0) return false;
    dispatch_scene_on_enter(sm->app, sm->stack[sm->depth - 1]);
    return true;
}

bool scene_manager_search_and_switch_to_previous_scene(SceneManager* sm, uint32_t scene_id) {
    sm->search_prev_calls++;
    if(sm->depth < 2) return false;
    for(size_t i = sm->depth - 1; i > 0; i--) {
        if(sm->stack[i - 1] == scene_id) {
            uint32_t cur = sm->stack[sm->depth - 1];
            sm->depth = i;
            dispatch_scene_on_exit(sm->app, cur);
            dispatch_scene_on_enter(sm->app, scene_id);
            return true;
        }
    }
    return false;
}

uint32_t scene_manager_get_current_scene(SceneManager* sm) {
    assert(sm->depth > 0);
    return sm->stack[sm->depth - 1];
}

void notification_message(NotificationApp* app, const NotificationSequence* sequence) {
    if(sequence == &sequence_success) {
        app->success_count++;
    } else if(sequence == &sequence_error) {
        app->error_count++;
    } else {
        app->other_count++;
    }
}

bool passkey_store_load_by_index(
    const Fido2CredentialStore* store,
    const char* dir,
    size_t index,
    Fido2CredentialRecord* out_record) {
    UNUSED(dir);
    if(!g_store_mock.load_should_succeed || !store || index >= store->count) {
        return false;
    }
    memset(out_record, 0, sizeof(*out_record));
    snprintf(out_record->rp_id, sizeof(out_record->rp_id), "%s", store->entries[index].rp_id);
    snprintf(
        out_record->user_name,
        sizeof(out_record->user_name),
        "%s",
        store->entries[index].user_name);
    out_record->resident_key = store->entries[index].resident_key;
    out_record->cred_protect = store->entries[index].cred_protect;
    return true;
}

bool passkey_store_delete_by_index(Fido2CredentialStore* store, const char* dir, size_t index) {
    UNUSED(dir);
    g_store_mock.delete_calls++;
    g_store_mock.last_deleted_index = index;
    if(!g_store_mock.delete_should_succeed || !store || index >= store->count) {
        return false;
    }
    for(size_t i = index + 1; i < store->count; i++) {
        store->entries[i - 1] = store->entries[i];
    }
    store->count--;
    return true;
}

typedef struct {
    U2fApp app;
    Widget widget;
    DialogEx dialog;
    ViewDispatcher vd;
    SceneManager sm;
    NotificationApp notif;
    Fido2Engine engine;
} TestFixture;

static void fixture_init(TestFixture* f) {
    memset(f, 0, sizeof(*f));
    memset(&g_store_mock, 0, sizeof(g_store_mock));
    g_store_mock.load_should_succeed = true;
    g_store_mock.delete_should_succeed = true;

    f->vd.app = &f->app;
    f->sm.app = &f->app;
    f->app.widget = &f->widget;
    f->app.dialog = &f->dialog;
    f->app.view_dispatcher = &f->vd;
    f->app.scene_manager = &f->sm;
    f->app.notifications = &f->notif;
    f->app.fido2_engine = &f->engine;

    snprintf(f->engine.store_dir, sizeof(f->engine.store_dir), "/ext/u2f/passkeys");
    f->engine.store.count = 2;
    snprintf(
        f->engine.store.entries[0].rp_id, sizeof(f->engine.store.entries[0].rp_id), "github.com");
    snprintf(
        f->engine.store.entries[0].user_name,
        sizeof(f->engine.store.entries[0].user_name),
        "alice@example.com");
    f->engine.store.entries[0].resident_key = true;
    f->engine.store.entries[0].cred_protect = 1;

    snprintf(
        f->engine.store.entries[1].rp_id, sizeof(f->engine.store.entries[1].rp_id), "gitlab.com");
    f->engine.store.entries[1].user_name[0] = '\0';
    f->engine.store.entries[1].resident_key = true;
    f->engine.store.entries[1].cred_protect = 2;

    f->app.selected_passkey = 0;
    f->sm.stack[0] = U2fScenePasskeys;
    f->sm.depth = 1;
}

static void enter_detail_scene(TestFixture* f) {
    scene_manager_next_scene(&f->sm, U2fScenePasskeyDetail);
    assert(scene_manager_get_current_scene(&f->sm) == U2fScenePasskeyDetail);
    assert(f->vd.current_view == U2fAppViewWidget);
    assert(f->widget.has_right_button);
    assert(strcmp(f->widget.right_button_text, "Delete") == 0);
}

static void test_detail_routes_to_confirm_without_deleting(void) {
    TestFixture f;
    fixture_init(&f);
    enter_detail_scene(&f);

    // Short Right press on detail screen must open U2fScenePasskeyDelete without deleting
    f.widget.right_button_cb(GuiButtonTypeRight, InputTypeShort, f.widget.right_button_ctx);

    assert(scene_manager_get_current_scene(&f.sm) == U2fScenePasskeyDelete);
    assert(f.vd.current_view == U2fAppViewDialog);
    assert(g_store_mock.delete_calls == 0);
    assert(f.engine.store.count == 2);
    assert(f.notif.success_count == 0);
    assert(f.notif.error_count == 0);

    assert(strcmp(f.dialog.header, "Delete passkey?") == 0);
    assert(strcmp(f.dialog.text, "github.com\nalice@example.com") == 0);
    assert(strcmp(f.dialog.left_button, "Cancel") == 0);
    assert(strcmp(f.dialog.right_button, "Delete") == 0);
    assert(f.dialog.callback != NULL);
    assert(f.dialog.context == &f.app);
}

static void test_cancel_and_back_abort_without_deleting(void) {
    TestFixture f;
    fixture_init(&f);
    enter_detail_scene(&f);

    // Open confirm dialog, then press Left ("Cancel")
    f.widget.right_button_cb(GuiButtonTypeRight, InputTypeShort, f.widget.right_button_ctx);
    assert(scene_manager_get_current_scene(&f.sm) == U2fScenePasskeyDelete);
    unsigned resets_before = f.dialog.reset_count;

    f.dialog.callback(DialogExResultLeft, f.dialog.context);

    assert(scene_manager_get_current_scene(&f.sm) == U2fScenePasskeyDetail);
    assert(f.vd.current_view == U2fAppViewWidget);
    assert(f.dialog.reset_count > resets_before);
    assert(f.dialog.callback == NULL);
    assert(g_store_mock.delete_calls == 0);
    assert(f.engine.store.count == 2);
    assert(f.notif.success_count == 0);
    assert(f.notif.error_count == 0);

    // Open confirm dialog again, then press hardware Back
    f.widget.right_button_cb(GuiButtonTypeRight, InputTypeShort, f.widget.right_button_ctx);
    assert(scene_manager_get_current_scene(&f.sm) == U2fScenePasskeyDelete);

    assert(scene_manager_handle_back_event(&f.sm));

    assert(scene_manager_get_current_scene(&f.sm) == U2fScenePasskeyDetail);
    assert(f.vd.current_view == U2fAppViewWidget);
    assert(g_store_mock.delete_calls == 0);
    assert(f.engine.store.count == 2);
    assert(f.notif.success_count == 0);
    assert(f.notif.error_count == 0);
}

static void test_confirm_deletes_notifies_and_returns_to_passkeys(void) {
    TestFixture f;
    fixture_init(&f);
    enter_detail_scene(&f);

    f.widget.right_button_cb(GuiButtonTypeRight, InputTypeShort, f.widget.right_button_ctx);
    assert(scene_manager_get_current_scene(&f.sm) == U2fScenePasskeyDelete);

    f.dialog.callback(DialogExResultRight, f.dialog.context);

    assert(g_store_mock.delete_calls == 1);
    assert(g_store_mock.last_deleted_index == 0);
    assert(f.engine.store.count == 1);
    assert(strcmp(f.engine.store.entries[0].rp_id, "gitlab.com") == 0);
    assert(f.notif.success_count == 1);
    assert(f.notif.error_count == 0);
    assert(scene_manager_get_current_scene(&f.sm) == U2fScenePasskeys);
    assert(f.dialog.callback == NULL);
}

static void test_empty_username_and_truncation(void) {
    TestFixture f;
    fixture_init(&f);

    // Empty username renders "(none)"
    f.app.selected_passkey = 1;
    enter_detail_scene(&f);
    f.widget.right_button_cb(GuiButtonTypeRight, InputTypeShort, f.widget.right_button_ctx);
    assert(strcmp(f.dialog.text, "gitlab.com\n(none)") == 0);

    // Long rp_id and user_name are truncated to fit the 128x64 screen
    snprintf(
        f.engine.store.entries[1].rp_id,
        sizeof(f.engine.store.entries[1].rp_id),
        "very-long-relying-party-domain-name.example.org");
    snprintf(
        f.engine.store.entries[1].user_name,
        sizeof(f.engine.store.entries[1].user_name),
        "extremely-long-account-identifier@example.org");
    u2f_scene_passkey_delete_on_enter(&f.app);

    const char* nl = strchr(f.dialog.text, '\n');
    assert(nl != NULL);
    assert((size_t)(nl - f.dialog.text) <= 22);
    assert(strlen(nl + 1) <= 22);
    assert(strncmp(f.dialog.text, "very-long-relying-part", 22) == 0);
    assert(strncmp(nl + 1, "extremely-long-account", 22) == 0);
}

static void test_failed_deletion_plays_error_not_success(void) {
    TestFixture f;
    fixture_init(&f);
    g_store_mock.delete_should_succeed = false;
    enter_detail_scene(&f);

    f.widget.right_button_cb(GuiButtonTypeRight, InputTypeShort, f.widget.right_button_ctx);
    assert(scene_manager_get_current_scene(&f.sm) == U2fScenePasskeyDelete);

    f.dialog.callback(DialogExResultRight, f.dialog.context);

    assert(g_store_mock.delete_calls == 1);
    assert(f.engine.store.count == 2);
    assert(f.notif.success_count == 0);
    assert(f.notif.error_count == 1);
    assert(scene_manager_get_current_scene(&f.sm) == U2fScenePasskeys);
}

static void test_out_of_bounds_in_on_enter_and_on_event(void) {
    // 1) Store emptied concurrently before on_enter
    TestFixture f;
    fixture_init(&f);
    enter_detail_scene(&f);
    f.engine.store.count = 0;

    f.widget.right_button_cb(GuiButtonTypeRight, InputTypeShort, f.widget.right_button_ctx);
    assert(scene_manager_get_current_scene(&f.sm) == U2fScenePasskeys);
    assert(g_store_mock.delete_calls == 0);
    assert(f.notif.success_count == 0);

    // 2) Store emptied concurrently while confirmation dialog is open (before Confirm)
    fixture_init(&f);
    enter_detail_scene(&f);
    f.widget.right_button_cb(GuiButtonTypeRight, InputTypeShort, f.widget.right_button_ctx);
    assert(scene_manager_get_current_scene(&f.sm) == U2fScenePasskeyDelete);

    f.engine.store.count = 0;
    f.dialog.callback(DialogExResultRight, f.dialog.context);
    assert(g_store_mock.delete_calls == 0);
    assert(f.notif.success_count == 0);
    assert(f.notif.error_count == 0);
    assert(scene_manager_get_current_scene(&f.sm) == U2fScenePasskeys);

    // 3) NULL fido2_engine on_enter
    fixture_init(&f);
    enter_detail_scene(&f);
    f.app.fido2_engine = NULL;
    f.widget.right_button_cb(GuiButtonTypeRight, InputTypeShort, f.widget.right_button_ctx);
    assert(scene_manager_get_current_scene(&f.sm) == U2fScenePasskeys);
    assert(g_store_mock.delete_calls == 0);
}

int main(void) {
    test_detail_routes_to_confirm_without_deleting();
    test_cancel_and_back_abort_without_deleting();
    test_confirm_deletes_notifies_and_returns_to_passkeys();
    test_empty_username_and_truncation();
    test_failed_deletion_plays_error_not_success();
    test_out_of_bounds_in_on_enter_and_on_event();
    puts("u2f_passkey_delete: ok");
    return 0;
}
