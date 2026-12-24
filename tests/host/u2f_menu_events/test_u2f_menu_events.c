// Host regression test for U2F menu and passkeys custom event namespacing,
// explicit USB connect/disconnect handling, and warning event forwarding.

#include "u2f_scene_menu.c"
#include "u2f_scene_passkeys.c"
#include "u2f_scene_warning.c"

#define SUBMENU_MAX_ITEMS 40
#define SCENE_STACK_MAX   16

typedef struct {
    char label[64];
    uint32_t index;
    SubmenuItemCallback callback;
    void* callback_ctx;
} SubmenuItemStub;

struct Submenu {
    unsigned reset_count;
    char header[48];
    SubmenuItemStub items[SUBMENU_MAX_ITEMS];
    size_t count;
    uint32_t selected_index;
    unsigned change_label_calls;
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
    uint32_t scene_state[U2fSceneNum];
    unsigned next_scene_calls;
    unsigned prev_scene_calls;
};

static struct {
    bool warning_seen;
    unsigned mark_warning_seen_calls;
    unsigned set_always_uv_calls;
} g_mock;

static void dispatch_scene_on_enter(U2fApp* app, uint32_t scene_id) {
    switch(scene_id) {
    case U2fSceneMenu:
        u2f_scene_menu_on_enter(app);
        break;
    case U2fScenePasskeys:
        u2f_scene_passkeys_on_enter(app);
        break;
    case U2fSceneWarning:
        u2f_scene_warning_on_enter(app);
        break;
    default:
        break;
    }
}

static bool dispatch_scene_on_event(U2fApp* app, uint32_t scene_id, SceneManagerEvent event) {
    switch(scene_id) {
    case U2fSceneMenu:
        return u2f_scene_menu_on_event(app, event);
    case U2fScenePasskeys:
        return u2f_scene_passkeys_on_event(app, event);
    case U2fSceneWarning:
        return u2f_scene_warning_on_event(app, event);
    default:
        return false;
    }
}

static void dispatch_scene_on_exit(U2fApp* app, uint32_t scene_id) {
    switch(scene_id) {
    case U2fSceneMenu:
        u2f_scene_menu_on_exit(app);
        break;
    case U2fScenePasskeys:
        u2f_scene_passkeys_on_exit(app);
        break;
    case U2fSceneWarning:
        u2f_scene_warning_on_exit(app);
        break;
    default:
        break;
    }
}

/* GUI / SceneManager / FIDO2 stubs */

void submenu_reset(Submenu* submenu) {
    submenu->reset_count++;
    submenu->header[0] = '\0';
    submenu->count = 0;
    submenu->selected_index = 0;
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
    assert(submenu->count < SUBMENU_MAX_ITEMS);
    SubmenuItemStub* item = &submenu->items[submenu->count++];
    snprintf(item->label, sizeof(item->label), "%s", label ? label : "");
    item->index = index;
    item->callback = callback;
    item->callback_ctx = callback_context;
}

void submenu_change_item_label(Submenu* submenu, uint32_t index, const char* label) {
    submenu->change_label_calls++;
    for(size_t i = 0; i < submenu->count; i++) {
        if(submenu->items[i].index == index) {
            snprintf(
                submenu->items[i].label, sizeof(submenu->items[i].label), "%s", label ? label : "");
            return;
        }
    }
    assert(false);
}

void submenu_set_selected_item(Submenu* submenu, uint32_t index) {
    submenu->selected_index = index;
}

uint32_t submenu_get_selected_item(Submenu* submenu) {
    return submenu->selected_index;
}

static const char* submenu_find_label(const Submenu* submenu, uint32_t index) {
    for(size_t i = 0; i < submenu->count; i++) {
        if(submenu->items[i].index == index) {
            return submenu->items[i].label;
        }
    }
    return NULL;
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
    sm->next_scene_calls++;
    if(sm->depth > 0) {
        dispatch_scene_on_exit(sm->app, sm->stack[sm->depth - 1]);
    }
    assert(sm->depth < SCENE_STACK_MAX);
    sm->stack[sm->depth++] = next_scene_id;
    dispatch_scene_on_enter(sm->app, next_scene_id);
}

bool scene_manager_previous_scene(SceneManager* sm) {
    sm->prev_scene_calls++;
    if(sm->depth == 0) return false;
    uint32_t cur = sm->stack[--sm->depth];
    dispatch_scene_on_exit(sm->app, cur);
    if(sm->depth == 0) return false;
    dispatch_scene_on_enter(sm->app, sm->stack[sm->depth - 1]);
    return true;
}

void scene_manager_set_scene_state(SceneManager* sm, uint32_t scene_id, uint32_t state) {
    assert(scene_id < U2fSceneNum);
    sm->scene_state[scene_id] = state;
}

uint32_t scene_manager_get_scene_state(const SceneManager* sm, uint32_t scene_id) {
    assert(scene_id < U2fSceneNum);
    return sm->scene_state[scene_id];
}

uint32_t scene_manager_get_current_scene(SceneManager* sm) {
    assert(sm->depth > 0);
    return sm->stack[sm->depth - 1];
}

bool fido2_pin_is_set(const Fido2PinState* state) {
    return state && state->pin_set;
}

uint8_t fido2_pin_get_retries(const Fido2PinState* state) {
    return state ? state->pin_retries : 0;
}

bool fido2_uv_pin_is_set(const Fido2PinState* state) {
    return state && state->uv_pin_set;
}

uint8_t fido2_uv_pin_get_retries(const Fido2PinState* state) {
    return state ? state->uv_pin_retries : 0;
}

bool fido2_engine_get_always_uv(const Fido2Engine* engine) {
    return engine && engine->state.always_uv;
}

bool fido2_engine_set_always_uv(Fido2Engine* engine, bool always_uv) {
    g_mock.set_always_uv_calls++;
    if(!engine) return false;
    engine->state.always_uv = always_uv;
    return true;
}

bool fido2_engine_get_warning_seen(const Fido2Engine* engine) {
    UNUSED(engine);
    return g_mock.warning_seen;
}

bool fido2_engine_mark_warning_seen(Fido2Engine* engine) {
    UNUSED(engine);
    g_mock.mark_warning_seen_calls++;
    g_mock.warning_seen = true;
    return true;
}

/* Test fixture & helpers */

typedef struct {
    U2fApp app;
    Submenu submenu;
    DialogEx dialog;
    ViewDispatcher vd;
    SceneManager sm;
    Fido2Engine engine;
} TestFixture;

static void fixture_init(TestFixture* f, bool pin_set, bool warning_seen, size_t passkey_count) {
    memset(f, 0, sizeof(*f));
    memset(&g_mock, 0, sizeof(g_mock));
    g_mock.warning_seen = warning_seen;

    f->vd.app = &f->app;
    f->sm.app = &f->app;
    f->app.submenu = &f->submenu;
    f->app.dialog = &f->dialog;
    f->app.view_dispatcher = &f->vd;
    f->app.scene_manager = &f->sm;
    f->app.fido2_engine = &f->engine;
    f->app.u2f_ready = true;
    f->app.usb_connected = true;

    f->engine.pin.pin_set = pin_set;
    f->engine.pin.pin_retries = FIDO2_PIN_RETRIES_MAX;
    f->engine.store.count = passkey_count;
    for(size_t i = 0; i < passkey_count; i++) {
        snprintf(
            f->engine.store.entries[i].rp_id,
            sizeof(f->engine.store.entries[i].rp_id),
            "site%u.example",
            (unsigned)i);
        snprintf(
            f->engine.store.entries[i].user_name,
            sizeof(f->engine.store.entries[i].user_name),
            "user%u",
            (unsigned)i);
    }

    scene_manager_next_scene(&f->sm, U2fSceneMain);
    scene_manager_next_scene(&f->sm, U2fSceneMenu);
}

static void click_submenu_index(TestFixture* f, uint32_t index) {
    for(size_t i = 0; i < f->submenu.count; i++) {
        if(f->submenu.items[i].index == index) {
            assert(f->submenu.items[i].callback != NULL);
            f->submenu.items[i].callback(f->submenu.items[i].callback_ctx, index);
            return;
        }
    }
    assert(false);
}

/* Tests */

static void test_menu_global_custom_events_never_trigger_items(void) {
    TestFixture f;
    fixture_init(&f, true, true, 2);
    assert(scene_manager_get_current_scene(&f.sm) == U2fSceneMenu);

    unsigned next_before = f.sm.next_scene_calls;
    unsigned prev_before = f.sm.prev_scene_calls;
    unsigned label_changes_before = f.submenu.change_label_calls;

    for(uint32_t ev = U2fCustomEventNone; ev <= U2fCustomEventErrorBack; ev++) {
        if(ev == U2fCustomEventConnect) {
            f.app.usb_connected = false;
            f.app.management_unlocked = true;
            assert(scene_manager_handle_custom_event(&f.sm, ev));
            assert(f.app.usb_connected == true);
            assert(f.app.management_unlocked == true);
        } else if(ev == U2fCustomEventDisconnect) {
            f.app.usb_connected = true;
            f.app.management_unlocked = true;
            assert(scene_manager_handle_custom_event(&f.sm, ev));
            assert(f.app.usb_connected == false);
            assert(f.app.management_unlocked == false);
        } else {
            f.app.usb_connected = true;
            f.app.management_unlocked = true;
            assert(!scene_manager_handle_custom_event(&f.sm, ev));
            assert(f.app.usb_connected == true);
            assert(f.app.management_unlocked == true);
        }

        assert(scene_manager_get_current_scene(&f.sm) == U2fSceneMenu);
        assert(f.sm.next_scene_calls == next_before);
        assert(f.sm.prev_scene_calls == prev_before);
        assert(f.submenu.change_label_calls == label_changes_before);
        assert(g_mock.set_always_uv_calls == 0);
        assert(!f.engine.state.always_uv);
        assert(!f.app.pending_always_uv);
    }
}

static void test_menu_selection_navigates_and_preserves_cursor(void) {
    TestFixture f;
    fixture_init(&f, false, true, 2);
    assert(scene_manager_get_current_scene(&f.sm) == U2fSceneMenu);

    click_submenu_index(&f, MenuPasskeys);
    assert(scene_manager_get_current_scene(&f.sm) == U2fScenePasskeys);
    assert(scene_manager_handle_back_event(&f.sm));
    assert(scene_manager_get_current_scene(&f.sm) == U2fSceneMenu);
    assert(submenu_get_selected_item(&f.submenu) == MenuPasskeys);

    click_submenu_index(&f, MenuPin);
    assert(scene_manager_get_current_scene(&f.sm) == U2fScenePin);
    assert(scene_manager_handle_back_event(&f.sm));
    assert(scene_manager_get_current_scene(&f.sm) == U2fSceneMenu);
    assert(submenu_get_selected_item(&f.submenu) == MenuPin);

    click_submenu_index(&f, MenuUvPin);
    assert(scene_manager_get_current_scene(&f.sm) == U2fSceneUvPin);
    assert(scene_manager_handle_back_event(&f.sm));
    assert(scene_manager_get_current_scene(&f.sm) == U2fSceneMenu);
    assert(submenu_get_selected_item(&f.submenu) == MenuUvPin);

    // Require PIN toggle with PIN configured updates label in-place
    f.engine.pin.pin_set = true;
    click_submenu_index(&f, MenuAlwaysUv);
    assert(scene_manager_get_current_scene(&f.sm) == U2fSceneMenu);
    assert(f.engine.state.always_uv == true);
    assert(strcmp(submenu_find_label(&f.submenu, MenuAlwaysUv), "Require PIN: ON") == 0);
    assert(scene_manager_get_scene_state(&f.sm, U2fSceneMenu) == MenuAlwaysUv);

    f.engine.pin.pin_set = false;
    click_submenu_index(&f, MenuDeletePasskeys);
    assert(scene_manager_get_current_scene(&f.sm) == U2fSceneReset);
    assert(f.app.reset_mode == U2fResetModePasskeys);
    assert(scene_manager_handle_back_event(&f.sm));
    assert(scene_manager_get_current_scene(&f.sm) == U2fSceneMenu);
    assert(submenu_get_selected_item(&f.submenu) == MenuDeletePasskeys);

    click_submenu_index(&f, MenuResetLegacyU2f);
    assert(scene_manager_get_current_scene(&f.sm) == U2fSceneReset);
    assert(f.app.reset_mode == U2fResetModeLegacyKey);
    assert(scene_manager_handle_back_event(&f.sm));
    assert(scene_manager_get_current_scene(&f.sm) == U2fSceneMenu);
    assert(submenu_get_selected_item(&f.submenu) == MenuResetLegacyU2f);

    click_submenu_index(&f, MenuAbout);
    assert(scene_manager_get_current_scene(&f.sm) == U2fSceneAbout);
    assert(scene_manager_handle_back_event(&f.sm));
    assert(scene_manager_get_current_scene(&f.sm) == U2fSceneMenu);
    assert(submenu_get_selected_item(&f.submenu) == MenuAbout);
}

static void assert_passkeys_ignores_global_events(size_t passkey_count) {
    TestFixture f;
    fixture_init(&f, false, true, passkey_count);
    click_submenu_index(&f, MenuPasskeys);
    assert(scene_manager_get_current_scene(&f.sm) == U2fScenePasskeys);

    unsigned next_before = f.sm.next_scene_calls;
    unsigned prev_before = f.sm.prev_scene_calls;

    for(uint32_t ev = U2fCustomEventNone; ev <= U2fCustomEventErrorBack; ev++) {
        if(ev == U2fCustomEventConnect) {
            f.app.usb_connected = false;
            f.app.management_unlocked = true;
            assert(scene_manager_handle_custom_event(&f.sm, ev));
            assert(f.app.usb_connected == true);
            assert(f.app.management_unlocked == true);
        } else if(ev == U2fCustomEventDisconnect) {
            f.app.usb_connected = true;
            f.app.management_unlocked = true;
            assert(scene_manager_handle_custom_event(&f.sm, ev));
            assert(f.app.usb_connected == false);
            assert(f.app.management_unlocked == false);
        } else {
            f.app.usb_connected = true;
            f.app.management_unlocked = true;
            assert(!scene_manager_handle_custom_event(&f.sm, ev));
            assert(f.app.usb_connected == true);
            assert(f.app.management_unlocked == true);
        }

        assert(scene_manager_get_current_scene(&f.sm) == U2fScenePasskeys);
        assert(f.sm.next_scene_calls == next_before);
        assert(f.sm.prev_scene_calls == prev_before);
    }

    // Out-of-range and sentinel custom events must not open detail
    assert(!scene_manager_handle_custom_event(&f.sm, UINT32_MAX));
    assert(!scene_manager_handle_custom_event(&f.sm, PasskeysEvtSelectBase - 1));
    assert(
        !scene_manager_handle_custom_event(&f.sm, PasskeysEvtSelectBase + FIDO2_MAX_CREDENTIALS));
    if(passkey_count < FIDO2_MAX_CREDENTIALS) {
        assert(!scene_manager_handle_custom_event(&f.sm, PasskeysEvtSelectBase + passkey_count));
    }
    assert(scene_manager_get_current_scene(&f.sm) == U2fScenePasskeys);
    assert(f.sm.next_scene_calls == next_before);
}

static void test_passkeys_global_custom_events_and_bounds(void) {
    assert_passkeys_ignores_global_events(0);
    assert_passkeys_ignores_global_events(2);
    assert_passkeys_ignores_global_events(FIDO2_MAX_CREDENTIALS);

    // NULL fido2_engine must not crash or open detail
    TestFixture f;
    fixture_init(&f, false, true, 0);
    click_submenu_index(&f, MenuPasskeys);
    f.app.fido2_engine = NULL;
    assert(!scene_manager_handle_custom_event(&f.sm, PasskeysEvtSelectBase));
    assert(scene_manager_get_current_scene(&f.sm) == U2fScenePasskeys);
}

static void test_passkeys_valid_selection_opens_detail(void) {
    TestFixture f;
    fixture_init(&f, false, true, FIDO2_MAX_CREDENTIALS);
    click_submenu_index(&f, MenuPasskeys);
    assert(scene_manager_get_current_scene(&f.sm) == U2fScenePasskeys);
    assert(f.submenu.count == FIDO2_MAX_CREDENTIALS + 1); // +1 for "Search..." item

    // First entry (index 0)
    click_submenu_index(&f, 0);
    assert(scene_manager_get_current_scene(&f.sm) == U2fScenePasskeyDetail);
    assert(f.app.selected_passkey == 0);
    assert(scene_manager_handle_back_event(&f.sm));
    assert(scene_manager_get_current_scene(&f.sm) == U2fScenePasskeys);

    // Last entry (index FIDO2_MAX_CREDENTIALS - 1)
    uint32_t last = FIDO2_MAX_CREDENTIALS - 1;
    click_submenu_index(&f, last);
    assert(scene_manager_get_current_scene(&f.sm) == U2fScenePasskeyDetail);
    assert(f.app.selected_passkey == last);
}

static void test_warning_forwarded_events_never_open_reset(void) {
    const uint32_t host_events[] = {
        U2fCustomEventRegister,
        U2fCustomEventAuth,
        U2fCustomEventFido2Prompt,
    };

    for(size_t i = 0; i < sizeof(host_events) / sizeof(host_events[0]); i++) {
        TestFixture f;
        fixture_init(&f, false, false, 2);
        assert(scene_manager_get_current_scene(&f.sm) == U2fSceneWarning);

        // USB connect/disconnect on warning updates flags without dismissing warning
        f.app.usb_connected = true;
        f.app.management_unlocked = true;
        assert(scene_manager_handle_custom_event(&f.sm, U2fCustomEventDisconnect));
        assert(!f.app.usb_connected);
        assert(!f.app.management_unlocked);
        assert(scene_manager_get_current_scene(&f.sm) == U2fSceneWarning);

        assert(scene_manager_handle_custom_event(&f.sm, U2fCustomEventConnect));
        assert(f.app.usb_connected);
        assert(scene_manager_get_current_scene(&f.sm) == U2fSceneWarning);

        // Forwarded host event dismisses warning to U2fSceneMenu and never opens U2fSceneReset
        assert(!scene_manager_handle_custom_event(&f.sm, host_events[i]));
        assert(g_mock.warning_seen);
        assert(scene_manager_get_current_scene(&f.sm) == U2fSceneMenu);
    }
}

int main(void) {
    test_menu_global_custom_events_never_trigger_items();
    test_menu_selection_navigates_and_preserves_cursor();
    test_passkeys_global_custom_events_and_bounds();
    test_passkeys_valid_selection_opens_detail();
    test_warning_forwarded_events_never_open_reset();
    puts("u2f_menu_events: ok");
    return 0;
}
