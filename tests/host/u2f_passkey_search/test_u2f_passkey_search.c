// Host regression test for sorted passkey submenu, TextInput search/clear filter,
// slot capacity headers, raw index preservation through detail & delete, and full
// Fido2CredentialRecord metadata formatting.

#include "u2f_scene_passkeys.c"
#include "u2f_scene_passkey_search.c"
#include "u2f_scene_passkey_detail.c"
#include "u2f_scene_passkey_delete.c"

#define SUBMENU_ITEMS_MAX 40
#define SCENE_STACK_MAX   16

typedef struct {
    char label[96];
    uint32_t index;
    SubmenuItemCallback callback;
    void* context;
} MockSubmenuItem;

struct Submenu {
    unsigned reset_count;
    char header[64];
    MockSubmenuItem items[SUBMENU_ITEMS_MAX];
    size_t count;
    uint32_t selected;
};

struct TextInput {
    unsigned reset_count;
    char header[64];
    size_t min_len;
    TextInputCallback callback;
    void* context;
    char* text_buffer;
    size_t text_buffer_size;
    bool clear_default_text;
};

struct Widget {
    unsigned reset_count;
    bool has_right_button;
    char right_button_text[32];
    ButtonCallback right_button_cb;
    void* right_button_ctx;
    char scroll_text[1536];
    char string_text[128];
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

struct SceneManager {
    U2fApp* app;
    uint32_t stack[SCENE_STACK_MAX];
    size_t depth;
};

struct NotificationApp {
    unsigned success_count;
    unsigned error_count;
};

const NotificationSequence sequence_success = {.name = "success"};
const NotificationSequence sequence_error = {.name = "error"};

static struct {
    Fido2CredentialRecord records[FIDO2_MAX_CREDENTIALS];
    bool load_should_succeed;
    unsigned load_calls;
    unsigned delete_calls;
    size_t last_deleted_index;
} g_mock;

static void dispatch_scene_on_enter(U2fApp* app, uint32_t scene_id) {
    switch(scene_id) {
    case U2fSceneMenu:
        app->passkey_search_query[0] = '\0';
        break;
    case U2fScenePasskeys:
        u2f_scene_passkeys_on_enter(app);
        break;
    case U2fScenePasskeySearch:
        u2f_scene_passkey_search_on_enter(app);
        break;
    case U2fScenePasskeyDetail:
        u2f_scene_passkey_detail_on_enter(app);
        break;
    case U2fScenePasskeyDelete:
        u2f_scene_passkey_delete_on_enter(app);
        break;
    default:
        break;
    }
}

static bool dispatch_scene_on_event(U2fApp* app, uint32_t scene_id, SceneManagerEvent event) {
    switch(scene_id) {
    case U2fScenePasskeys:
        return u2f_scene_passkeys_on_event(app, event);
    case U2fScenePasskeySearch:
        return u2f_scene_passkey_search_on_event(app, event);
    case U2fScenePasskeyDetail:
        return u2f_scene_passkey_detail_on_event(app, event);
    case U2fScenePasskeyDelete:
        return u2f_scene_passkey_delete_on_event(app, event);
    default:
        return false;
    }
}

static void dispatch_scene_on_exit(U2fApp* app, uint32_t scene_id) {
    switch(scene_id) {
    case U2fScenePasskeys:
        u2f_scene_passkeys_on_exit(app);
        break;
    case U2fScenePasskeySearch:
        u2f_scene_passkey_search_on_exit(app);
        break;
    case U2fScenePasskeyDetail:
        u2f_scene_passkey_detail_on_exit(app);
        break;
    case U2fScenePasskeyDelete:
        u2f_scene_passkey_delete_on_exit(app);
        break;
    default:
        break;
    }
}

void submenu_reset(Submenu* submenu) {
    submenu->reset_count++;
    submenu->header[0] = '\0';
    submenu->count = 0;
    submenu->selected = 0;
}

void submenu_set_header(Submenu* submenu, const char* header) {
    snprintf(submenu->header, sizeof(submenu->header), "%s", header ? header : "");
}

void submenu_add_item(
    Submenu* submenu,
    const char* label,
    uint32_t index,
    SubmenuItemCallback callback,
    void* callback_context) {
    assert(submenu->count < SUBMENU_ITEMS_MAX);
    MockSubmenuItem* item = &submenu->items[submenu->count++];
    snprintf(item->label, sizeof(item->label), "%s", label ? label : "");
    item->index = index;
    item->callback = callback;
    item->context = callback_context;
}

void submenu_change_item_label(Submenu* submenu, uint32_t index, const char* label) {
    for(size_t i = 0; i < submenu->count; i++) {
        if(submenu->items[i].index == index) {
            snprintf(
                submenu->items[i].label, sizeof(submenu->items[i].label), "%s", label ? label : "");
            return;
        }
    }
}

void submenu_set_selected_item(Submenu* submenu, uint32_t index) {
    submenu->selected = index;
}

void text_input_reset(TextInput* text_input) {
    text_input->reset_count++;
    text_input->header[0] = '\0';
    text_input->min_len = 0;
    text_input->callback = NULL;
    text_input->context = NULL;
    text_input->text_buffer = NULL;
    text_input->text_buffer_size = 0;
    text_input->clear_default_text = false;
}

void text_input_set_header_text(TextInput* text_input, const char* text) {
    snprintf(text_input->header, sizeof(text_input->header), "%s", text ? text : "");
}

void text_input_set_minimum_length(TextInput* text_input, size_t minimum_length) {
    text_input->min_len = minimum_length;
}

void text_input_set_result_callback(
    TextInput* text_input,
    TextInputCallback callback,
    void* callback_context,
    char* text_buffer,
    size_t text_buffer_size,
    bool clear_default_text) {
    text_input->callback = callback;
    text_input->context = callback_context;
    text_input->text_buffer = text_buffer;
    text_input->text_buffer_size = text_buffer_size;
    text_input->clear_default_text = clear_default_text;
}

void widget_reset(Widget* widget) {
    widget->reset_count++;
    widget->has_right_button = false;
    widget->right_button_text[0] = '\0';
    widget->right_button_cb = NULL;
    widget->right_button_ctx = NULL;
    widget->scroll_text[0] = '\0';
    widget->string_text[0] = '\0';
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
    UNUSED(x);
    UNUSED(y);
    UNUSED(horizontal);
    UNUSED(vertical);
    UNUSED(font);
    snprintf(widget->string_text, sizeof(widget->string_text), "%s", text ? text : "");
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
    if(sm->depth > 0) {
        dispatch_scene_on_exit(sm->app, sm->stack[sm->depth - 1]);
    }
    assert(sm->depth < SCENE_STACK_MAX);
    sm->stack[sm->depth++] = next_scene_id;
    dispatch_scene_on_enter(sm->app, next_scene_id);
}

bool scene_manager_previous_scene(SceneManager* sm) {
    if(sm->depth == 0) return false;
    uint32_t cur = sm->stack[--sm->depth];
    dispatch_scene_on_exit(sm->app, cur);
    if(sm->depth == 0) return false;
    dispatch_scene_on_enter(sm->app, sm->stack[sm->depth - 1]);
    return true;
}

bool scene_manager_search_and_switch_to_previous_scene(SceneManager* sm, uint32_t scene_id) {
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
    }
}

bool passkey_store_load_by_index(
    const Fido2CredentialStore* store,
    const char* dir,
    size_t index,
    Fido2CredentialRecord* out_record) {
    UNUSED(dir);
    g_mock.load_calls++;
    if(!g_mock.load_should_succeed || !store || index >= store->count) {
        return false;
    }
    *out_record = g_mock.records[index];
    return true;
}

bool passkey_store_delete_by_index(Fido2CredentialStore* store, const char* dir, size_t index) {
    UNUSED(dir);
    g_mock.delete_calls++;
    g_mock.last_deleted_index = index;
    if(!store || index >= store->count) {
        return false;
    }
    for(size_t i = index + 1; i < store->count; i++) {
        store->entries[i - 1] = store->entries[i];
        g_mock.records[i - 1] = g_mock.records[i];
    }
    store->count--;
    return true;
}

typedef struct {
    U2fApp app;
    Submenu submenu;
    TextInput text_input;
    Widget widget;
    DialogEx dialog;
    ViewDispatcher vd;
    SceneManager sm;
    NotificationApp notif;
    Fido2Engine engine;
} TestFixture;

static void fixture_add_passkey(
    TestFixture* f,
    const char* rp_id,
    const char* user_name,
    const char* display_name,
    const uint8_t* user_id,
    size_t user_id_len,
    const uint8_t* cred_id,
    size_t cred_id_len,
    uint32_t created_at,
    bool resident,
    uint8_t protect,
    bool hmac) {
    size_t idx = f->engine.store.count++;
    assert(idx < FIDO2_MAX_CREDENTIALS);

    Fido2CredentialIndexEntry* e = &f->engine.store.entries[idx];
    memset(e, 0, sizeof(*e));
    e->in_use = true;
    e->resident_key = resident;
    e->cred_protect = protect;
    e->created_at = created_at;
    snprintf(e->rp_id, sizeof(e->rp_id), "%s", rp_id);
    snprintf(e->user_name, sizeof(e->user_name), "%s", user_name);

    Fido2CredentialRecord* r = &g_mock.records[idx];
    memset(r, 0, sizeof(*r));
    r->in_use = true;
    r->resident_key = resident;
    r->cred_protect = protect;
    r->hmac_secret = hmac;
    r->created_at = created_at;
    snprintf(r->rp_id, sizeof(r->rp_id), "%s", rp_id);
    snprintf(r->user_name, sizeof(r->user_name), "%s", user_name);
    snprintf(r->user_display_name, sizeof(r->user_display_name), "%s", display_name);
    if(user_id && user_id_len > 0) {
        memcpy(r->user_id, user_id, user_id_len);
        r->user_id_len = user_id_len;
    }
    if(cred_id && cred_id_len > 0) {
        memcpy(r->credential_id, cred_id, cred_id_len);
        r->credential_id_len = cred_id_len;
    }
}

static void fixture_init(TestFixture* f) {
    memset(f, 0, sizeof(*f));
    memset(&g_mock, 0, sizeof(g_mock));
    g_mock.load_should_succeed = true;

    f->vd.app = &f->app;
    f->sm.app = &f->app;
    f->app.submenu = &f->submenu;
    f->app.text_input = &f->text_input;
    f->app.widget = &f->widget;
    f->app.dialog = &f->dialog;
    f->app.view_dispatcher = &f->vd;
    f->app.scene_manager = &f->sm;
    f->app.notifications = &f->notif;
    f->app.fido2_engine = &f->engine;

    snprintf(f->engine.store_dir, sizeof(f->engine.store_dir), "/ext/u2f/passkeys");
    f->sm.stack[0] = U2fSceneMenu;
    f->sm.depth = 1;
}

static void click_submenu_item(TestFixture* f, size_t pos) {
    assert(pos < f->submenu.count);
    MockSubmenuItem* item = &f->submenu.items[pos];
    assert(item->callback != NULL);
    item->callback(item->context, item->index);
}

static void submit_search(TestFixture* f, const char* query) {
    assert(scene_manager_get_current_scene(&f->sm) == U2fScenePasskeySearch);
    assert(f->vd.current_view == U2fAppViewTextInput);
    assert(f->text_input.callback != NULL);
    assert(f->text_input.text_buffer != NULL);
    assert(f->text_input.min_len == 0);
    snprintf(f->text_input.text_buffer, f->text_input.text_buffer_size, "%s", query);
    f->text_input.callback(f->text_input.context);
}

static void test_empty_store_header_and_no_search(void) {
    TestFixture f;
    fixture_init(&f);

    scene_manager_next_scene(&f.sm, U2fScenePasskeys);
    assert(scene_manager_get_current_scene(&f.sm) == U2fScenePasskeys);
    assert(strcmp(f.submenu.header, "Passkeys (0/32)") == 0);
    assert(f.submenu.count == 1);
    assert(strcmp(f.submenu.items[0].label, "(No passkeys stored)") == 0);
    assert(f.submenu.items[0].callback == NULL);
    assert(g_mock.load_calls == 0);
}

static void test_sorted_listing_preserves_store_order_and_raw_indices(void) {
    TestFixture f;
    fixture_init(&f);

    // Insert in unsorted order with mixed case
    fixture_add_passkey(&f, "zoho.com", "bob", "Bob", NULL, 0, NULL, 0, 0, true, 1, false);
    fixture_add_passkey(
        &f, "GitHub.com", "charlie", "Charlie", NULL, 0, NULL, 0, 0, true, 1, false);
    fixture_add_passkey(&f, "github.com", "Alice", "Alice", NULL, 0, NULL, 0, 0, true, 1, false);
    fixture_add_passkey(&f, "apple.com", "dave", "Dave", NULL, 0, NULL, 0, 0, true, 1, false);

    scene_manager_next_scene(&f.sm, U2fScenePasskeys);
    assert(g_mock.load_calls == 0);
    assert(strcmp(f.submenu.header, "Passkeys (4/32)") == 0);
    assert(f.submenu.count == 5);

    // Top item is Search...
    assert(strcmp(f.submenu.items[0].label, "Search...") == 0);
    assert(f.submenu.items[0].index == PasskeysItemSearch);

    // Sorted order: apple.com (raw 3), github.com Alice (raw 2), GitHub.com charlie (raw 1), zoho.com (raw 0)
    assert(f.submenu.items[1].index == 3);
    assert(strstr(f.submenu.items[1].label, "apple.com") != NULL);

    assert(f.submenu.items[2].index == 2);
    assert(strstr(f.submenu.items[2].label, "github.com (Alice)") != NULL);

    assert(f.submenu.items[3].index == 1);
    assert(strstr(f.submenu.items[3].label, "GitHub.com (charlie)") != NULL);

    assert(f.submenu.items[4].index == 0);
    assert(strstr(f.submenu.items[4].label, "zoho.com") != NULL);

    // Raw store.entries order must remain untouched
    assert(strcmp(f.engine.store.entries[0].rp_id, "zoho.com") == 0);
    assert(strcmp(f.engine.store.entries[1].rp_id, "GitHub.com") == 0);
    assert(strcmp(f.engine.store.entries[2].rp_id, "github.com") == 0);
    assert(strcmp(f.engine.store.entries[3].rp_id, "apple.com") == 0);
}

static void test_search_filter_clear_and_back_behavior(void) {
    TestFixture f;
    fixture_init(&f);

    fixture_add_passkey(&f, "zoho.com", "alice@zoho", "", NULL, 0, NULL, 0, 0, true, 1, false);
    fixture_add_passkey(&f, "GitHub.com", "bob", "", NULL, 0, NULL, 0, 0, true, 1, false);
    fixture_add_passkey(&f, "gitlab.com", "ALICE", "", NULL, 0, NULL, 0, 0, true, 1, false);

    scene_manager_next_scene(&f.sm, U2fScenePasskeys);

    // Open Search... and filter by "alice" (matches user_name across gitlab.com and zoho.com)
    click_submenu_item(&f, 0);
    submit_search(&f, "alice");

    assert(scene_manager_get_current_scene(&f.sm) == U2fScenePasskeys);
    assert(strcmp(f.submenu.header, "Passkeys 2 (3/32)") == 0);
    assert(f.submenu.count == 4);
    assert(strcmp(f.submenu.items[0].label, "Clear filter") == 0);
    assert(strcmp(f.submenu.items[1].label, "Search...") == 0);
    // Sorted matches: gitlab.com (raw 2), zoho.com (raw 0)
    assert(f.submenu.items[2].index == 2);
    assert(f.submenu.items[3].index == 0);

    // Opening Search... and pressing Back must keep existing filter unchanged
    click_submenu_item(&f, 1);
    assert(scene_manager_get_current_scene(&f.sm) == U2fScenePasskeySearch);
    snprintf(f.text_input.text_buffer, f.text_input.text_buffer_size, "nonexistent");
    assert(scene_manager_handle_back_event(&f.sm));
    assert(scene_manager_get_current_scene(&f.sm) == U2fScenePasskeys);
    assert(strcmp(f.app.passkey_search_query, "alice") == 0);
    assert(strcmp(f.submenu.header, "Passkeys 2 (3/32)") == 0);

    // Filter with zero matches shows placeholder + Clear filter
    click_submenu_item(&f, 1);
    submit_search(&f, "no-such-rp");
    assert(strcmp(f.submenu.header, "Passkeys 0 (3/32)") == 0);
    assert(f.submenu.count == 3);
    assert(strcmp(f.submenu.items[0].label, "Clear filter") == 0);
    assert(strcmp(f.submenu.items[1].label, "Search...") == 0);
    assert(strcmp(f.submenu.items[2].label, "(No matching passkeys)") == 0);
    assert(f.submenu.items[2].callback == NULL);

    // Selecting Clear filter restores full sorted list
    click_submenu_item(&f, 0);
    assert(f.app.passkey_search_query[0] == '\0');
    assert(strcmp(f.submenu.header, "Passkeys (3/32)") == 0);
    assert(f.submenu.count == 4);
    assert(strcmp(f.submenu.items[0].label, "Search...") == 0);

    // Filter again, then press Back to exit Passkeys -> clears query
    click_submenu_item(&f, 0);
    submit_search(&f, "git");
    assert(strcmp(f.app.passkey_search_query, "git") == 0);
    assert(scene_manager_handle_back_event(&f.sm));
    assert(scene_manager_get_current_scene(&f.sm) == U2fSceneMenu);
    assert(f.app.passkey_search_query[0] == '\0');
}

static void test_filtered_selection_opens_detail_and_deletes_exact_record(void) {
    TestFixture f;
    fixture_init(&f);

    const uint8_t uid[] = {0xde, 0xad, 0xbe, 0xef};
    const uint8_t cid[] = {0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef};

    fixture_add_passkey(&f, "zoho.com", "zuser", "Z User", NULL, 0, NULL, 0, 0, true, 1, false);
    fixture_add_passkey(
        &f,
        "github.com",
        "octocat",
        "The Octocat",
        uid,
        sizeof(uid),
        cid,
        sizeof(cid),
        1735084800U, // 2024-12-25 00:00 UTC
        true,
        3,
        true);
    fixture_add_passkey(&f, "apple.com", "auser", "A User", NULL, 0, NULL, 0, 0, false, 2, false);

    scene_manager_next_scene(&f.sm, U2fScenePasskeys);

    // Search for "hub" -> matches github.com at raw index 1
    click_submenu_item(&f, 0);
    submit_search(&f, "hub");
    assert(strcmp(f.submenu.header, "Passkeys 1 (3/32)") == 0);
    assert(f.submenu.items[2].index == 1);

    // Select the matched passkey -> opens detail for raw index 1
    click_submenu_item(&f, 2);
    assert(scene_manager_get_current_scene(&f.sm) == U2fScenePasskeyDetail);
    assert(f.app.selected_passkey == 1);

    // Verify all metadata fields in detail scroll text
    assert(strstr(f.widget.scroll_text, "RP: github.com\n") != NULL);
    assert(strstr(f.widget.scroll_text, "Display: The Octocat\n") != NULL);
    assert(strstr(f.widget.scroll_text, "User: octocat\n") != NULL);
    assert(strstr(f.widget.scroll_text, "User ID: deadbeef\n") != NULL);
    assert(strstr(f.widget.scroll_text, "Cred ID: 0123456789abcdef\n") != NULL);
    assert(strstr(f.widget.scroll_text, "Created: 2024-12-25 00:00 UTC\n") != NULL);
    assert(strstr(f.widget.scroll_text, "Type: Discoverable\n") != NULL);
    assert(strstr(f.widget.scroll_text, "Protect: L3 +hmac") != NULL);

    // Delete it -> removes exact raw index 1 and returns to rebuilt filtered Passkeys list
    f.widget.right_button_cb(GuiButtonTypeRight, InputTypeShort, f.widget.right_button_ctx);
    assert(scene_manager_get_current_scene(&f.sm) == U2fScenePasskeyDelete);
    f.dialog.callback(DialogExResultRight, f.dialog.context);

    assert(g_mock.delete_calls == 1);
    assert(g_mock.last_deleted_index == 1);
    assert(f.engine.store.count == 2);
    assert(strcmp(f.engine.store.entries[0].rp_id, "zoho.com") == 0);
    assert(strcmp(f.engine.store.entries[1].rp_id, "apple.com") == 0);
    assert(scene_manager_get_current_scene(&f.sm) == U2fScenePasskeys);
    assert(strcmp(f.submenu.header, "Passkeys 0 (2/32)") == 0);
    assert(f.app.selected_passkey < f.engine.store.count);
}

static void test_detail_fallbacks_and_max_length_no_truncation(void) {
    TestFixture f;
    fixture_init(&f);

    // 1) Empty optional fields and created_at == 0
    fixture_add_passkey(&f, "example.org", "", "", NULL, 0, NULL, 0, 0, false, 1, false);
    scene_manager_next_scene(&f.sm, U2fScenePasskeys);
    click_submenu_item(&f, 1);
    assert(scene_manager_get_current_scene(&f.sm) == U2fScenePasskeyDetail);
    assert(strstr(f.widget.scroll_text, "RP: example.org\n") != NULL);
    assert(strstr(f.widget.scroll_text, "Display: (none)\n") != NULL);
    assert(strstr(f.widget.scroll_text, "User: (none)\n") != NULL);
    assert(strstr(f.widget.scroll_text, "User ID: (none)\n") != NULL);
    assert(strstr(f.widget.scroll_text, "Cred ID: (none)\n") != NULL);
    assert(strstr(f.widget.scroll_text, "Created: (unknown)\n") != NULL);
    assert(strstr(f.widget.scroll_text, "Type: Non-resident\n") != NULL);
    assert(strstr(f.widget.scroll_text, "Protect: L1") != NULL);

    // 2) Maximum-length fields fit cleanly without truncation
    char max_rp[FIDO2_MAX_RP_ID_LEN];
    char max_user[FIDO2_MAX_USER_NAME_LEN];
    char max_disp[FIDO2_MAX_DISPLAY_NAME_LEN];
    uint8_t max_uid[FIDO2_MAX_USER_ID_LEN];
    uint8_t max_cid[FIDO2_CREDENTIAL_ID_LEN];
    memset(max_rp, 'r', sizeof(max_rp) - 1);
    max_rp[sizeof(max_rp) - 1] = '\0';
    memset(max_user, 'u', sizeof(max_user) - 1);
    max_user[sizeof(max_user) - 1] = '\0';
    memset(max_disp, 'd', sizeof(max_disp) - 1);
    max_disp[sizeof(max_disp) - 1] = '\0';
    memset(max_uid, 0xab, sizeof(max_uid));
    memset(max_cid, 0xcd, sizeof(max_cid));

    fixture_add_passkey(
        &f,
        max_rp,
        max_user,
        max_disp,
        max_uid,
        sizeof(max_uid),
        max_cid,
        sizeof(max_cid),
        1704067200U, // 2024-01-01 00:00 UTC
        true,
        2,
        true);

    f.app.selected_passkey = 1;
    u2f_scene_passkey_detail_on_enter(&f.app);
    assert(strstr(f.widget.scroll_text, max_rp) != NULL);
    assert(strstr(f.widget.scroll_text, max_disp) != NULL);
    assert(strstr(f.widget.scroll_text, max_user) != NULL);
    assert(strstr(f.widget.scroll_text, "Created: 2024-01-01 00:00 UTC\n") != NULL);
    assert(strstr(f.widget.scroll_text, "Protect: L2 +hmac") != NULL);
}

int main(void) {
    test_empty_store_header_and_no_search();
    test_sorted_listing_preserves_store_order_and_raw_indices();
    test_search_filter_clear_and_back_behavior();
    test_filtered_selection_opens_detail_and_deletes_exact_record();
    test_detail_fallbacks_and_max_length_no_truncation();
    puts("u2f_passkey_search: ok");
    return 0;
}
