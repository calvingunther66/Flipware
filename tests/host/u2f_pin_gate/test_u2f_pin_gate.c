// Host regression test for session-cached FIDO2 PIN unlock gate for passkey management.
// Verifies:
// - MenuPasskeys and MenuDeletePasskeys are gated behind U2fScenePinGate when a FIDO2 PIN is set.
// - No stored passkey rp_id or user_name is exposed before PIN verification succeeds.
// - Correct PIN unlocks the session once, clears pin_input_buf, transitions to the requested
//   destination, and allows subsequent inspect/delete/reset actions without re-prompting.
// - Returning to U2fSceneMain, USB disconnect, or completing passkey wipe clears management_unlocked.
// - Wrong PINs decrement retries, 3 consecutive mismatches trigger FIDO2_ERR_PIN_AUTH_BLOCKED,
//   and 0 retries trigger FIDO2_ERR_PIN_BLOCKED with reset recovery.
// - Recovery paths from U2fScenePin (0 retries) and U2fSceneError (U2fAppErrorRollback) bypass
//   the PIN gate and reach U2fSceneReset directly.
// - When no FIDO2 PIN is set, MenuPasskeys and MenuDeletePasskeys open directly without a prompt.
// - MenuResetLegacyU2f is unaffected by the FIDO2 PIN gate.

#include "u2f_scene_main.c"
#include "u2f_scene_menu.c"
#include "u2f_scene_pin_gate.c"
#include "u2f_scene_passkeys.c"
#include "u2f_scene_passkey_detail.c"
#include "u2f_scene_passkey_delete.c"
#include "u2f_scene_pin.c"
#include "u2f_scene_reset.c"
#include "u2f_scene_error.c"

const Icon I_SDQuestion_35x43 = {0};

struct FuriTimer {
    bool active;
};

struct Widget {
    unsigned reset_count;
    bool has_left_button;
    char left_button_text[32];
    ButtonCallback left_button_cb;
    void* left_button_ctx;
    bool has_right_button;
    char right_button_text[32];
    ButtonCallback right_button_cb;
    void* right_button_ctx;
    char scroll_text[512];
};

struct TextInput {
    unsigned reset_count;
    char header[64];
    size_t min_len;
    TextInputCallback callback;
    void* callback_ctx;
    char* text_buffer;
    size_t text_buffer_size;
    bool clear_default_text;
};

struct U2fView {
    U2fViewActionCallback callback;
    void* callback_ctx;
    U2fViewMsg state;
};

#define SUBMENU_MAX_ITEMS 16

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
    unsigned stop_count;
};

#define SCENE_STACK_MAX 16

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
const NotificationSequence sequence_display_backlight_on = {.name = "backlight"};
const NotificationSequence sequence_single_vibro = {.name = "vibro"};
const NotificationSequence sequence_blink_magenta_10 = {.name = "blink_magenta"};
const NotificationSequence sequence_set_green_255 = {.name = "green"};
const NotificationSequence sequence_set_red_255 = {.name = "red"};
const NotificationSequence sequence_reset_rgb = {.name = "reset_rgb"};

static struct {
    char expected_pin[64];
    unsigned verify_calls;
    unsigned wipe_calls;
    unsigned delete_calls;
    unsigned legacy_reset_calls;
    bool warning_seen;
    struct FuriTimer timer_stub;
} g_mock;

static bool buffer_is_all_zero(const char* buf, size_t len) {
    for(size_t i = 0; i < len; i++) {
        if(buf[i] != 0) return false;
    }
    return true;
}

static bool submenu_contains_substring(const Submenu* submenu, const char* needle) {
    for(size_t i = 0; i < submenu->count; i++) {
        if(strstr(submenu->items[i].label, needle) != NULL) return true;
    }
    return false;
}

static void dispatch_scene_on_enter(U2fApp* app, uint32_t scene_id) {
    switch(scene_id) {
    case U2fSceneMain:
        u2f_scene_main_on_enter(app);
        break;
    case U2fSceneMenu:
        u2f_scene_menu_on_enter(app);
        break;
    case U2fScenePinGate:
        u2f_scene_pin_gate_on_enter(app);
        break;
    case U2fScenePasskeys:
        u2f_scene_passkeys_on_enter(app);
        break;
    case U2fScenePasskeyDetail:
        u2f_scene_passkey_detail_on_enter(app);
        break;
    case U2fScenePasskeyDelete:
        u2f_scene_passkey_delete_on_enter(app);
        break;
    case U2fScenePin:
        u2f_scene_pin_on_enter(app);
        break;
    case U2fSceneReset:
        u2f_scene_reset_on_enter(app);
        break;
    case U2fSceneError:
        u2f_scene_error_on_enter(app);
        break;
    default:
        break;
    }
}

static bool dispatch_scene_on_event(U2fApp* app, uint32_t scene_id, SceneManagerEvent event) {
    switch(scene_id) {
    case U2fSceneMain:
        return u2f_scene_main_on_event(app, event);
    case U2fSceneMenu:
        return u2f_scene_menu_on_event(app, event);
    case U2fScenePinGate:
        return u2f_scene_pin_gate_on_event(app, event);
    case U2fScenePasskeys:
        return u2f_scene_passkeys_on_event(app, event);
    case U2fScenePasskeyDetail:
        return u2f_scene_passkey_detail_on_event(app, event);
    case U2fScenePasskeyDelete:
        return u2f_scene_passkey_delete_on_event(app, event);
    case U2fScenePin:
        return u2f_scene_pin_on_event(app, event);
    case U2fSceneReset:
        return u2f_scene_reset_on_event(app, event);
    case U2fSceneError:
        return u2f_scene_error_on_event(app, event);
    default:
        return false;
    }
}

static void dispatch_scene_on_exit(U2fApp* app, uint32_t scene_id) {
    switch(scene_id) {
    case U2fSceneMain:
        u2f_scene_main_on_exit(app);
        break;
    case U2fSceneMenu:
        u2f_scene_menu_on_exit(app);
        break;
    case U2fScenePinGate:
        u2f_scene_pin_gate_on_exit(app);
        break;
    case U2fScenePasskeys:
        u2f_scene_passkeys_on_exit(app);
        break;
    case U2fScenePasskeyDetail:
        u2f_scene_passkey_detail_on_exit(app);
        break;
    case U2fScenePasskeyDelete:
        u2f_scene_passkey_delete_on_exit(app);
        break;
    case U2fScenePin:
        u2f_scene_pin_on_exit(app);
        break;
    case U2fSceneReset:
        u2f_scene_reset_on_exit(app);
        break;
    case U2fSceneError:
        u2f_scene_error_on_exit(app);
        break;
    default:
        break;
    }
}

/* Furi / GUI / Notification stubs */

FuriTimer* furi_timer_alloc(FuriTimerCallback func, FuriTimerType type, void* context) {
    UNUSED(func);
    UNUSED(type);
    UNUSED(context);
    return &g_mock.timer_stub;
}

void furi_timer_start(FuriTimer* timer, uint32_t ticks) {
    UNUSED(ticks);
    if(timer) timer->active = true;
}

void furi_timer_stop(FuriTimer* timer) {
    if(timer) timer->active = false;
}

void furi_timer_free(FuriTimer* timer) {
    if(timer) timer->active = false;
}

uint32_t furi_event_flag_set(FuriEventFlag* ef, uint32_t flags) {
    UNUSED(ef);
    return flags;
}

void dolphin_deed(DolphinDeed deed) {
    UNUSED(deed);
}

void widget_reset(Widget* widget) {
    widget->reset_count++;
    widget->has_left_button = false;
    widget->left_button_text[0] = '\0';
    widget->left_button_cb = NULL;
    widget->left_button_ctx = NULL;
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
    if(button_type == GuiButtonTypeLeft) {
        widget->has_left_button = true;
        snprintf(
            widget->left_button_text, sizeof(widget->left_button_text), "%s", text ? text : "");
        widget->left_button_cb = callback;
        widget->left_button_ctx = context;
    } else if(button_type == GuiButtonTypeRight) {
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

void widget_add_string_multiline_element(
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
    snprintf(widget->scroll_text, sizeof(widget->scroll_text), "%s", text ? text : "");
}

void widget_add_icon_element(Widget* widget, uint8_t x, uint8_t y, const Icon* icon) {
    UNUSED(widget);
    UNUSED(x);
    UNUSED(y);
    UNUSED(icon);
}

void text_input_reset(TextInput* text_input) {
    text_input->reset_count++;
    text_input->header[0] = '\0';
    text_input->min_len = 0;
    text_input->callback = NULL;
    text_input->callback_ctx = NULL;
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
    text_input->callback_ctx = callback_context;
    text_input->text_buffer = text_buffer;
    text_input->text_buffer_size = text_buffer_size;
    text_input->clear_default_text = clear_default_text;
}

void u2f_view_set_action_callback(U2fView* u2f, U2fViewActionCallback callback, void* context) {
    u2f->callback = callback;
    u2f->callback_ctx = context;
}

void u2f_view_set_state(U2fView* u2f, U2fViewMsg msg) {
    u2f->state = msg;
}

void u2f_view_set_prompt_info(U2fView* u2f, const char* rp_id, const char* account) {
    UNUSED(u2f);
    UNUSED(rp_id);
    UNUSED(account);
}

void u2f_view_set_uv_prompt(
    U2fView* u2f,
    const char* title,
    const char* rp_id,
    uint8_t retries_left,
    bool retry_warning,
    const char* back_hint) {
    UNUSED(u2f);
    UNUSED(title);
    UNUSED(rp_id);
    UNUSED(retries_left);
    UNUSED(retry_warning);
    UNUSED(back_hint);
}

void u2f_view_get_uv_seq(U2fView* u2f, char* out_seq, size_t cap) {
    UNUSED(u2f);
    if(out_seq && cap > 0) out_seq[0] = '\0';
}

void u2f_confirm_user_present(U2fData* instance) {
    UNUSED(instance);
}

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

void view_dispatcher_stop(ViewDispatcher* view_dispatcher) {
    view_dispatcher->stop_count++;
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

static uint32_t g_scene_state[U2fSceneNum];

void scene_manager_set_scene_state(SceneManager* sm, uint32_t scene_id, uint32_t state) {
    UNUSED(sm);
    g_scene_state[scene_id] = state;
}

uint32_t scene_manager_get_scene_state(const SceneManager* sm, uint32_t scene_id) {
    UNUSED(sm);
    return g_scene_state[scene_id];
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

void notification_message_block(NotificationApp* app, const NotificationSequence* sequence) {
    UNUSED(app);
    UNUSED(sequence);
}

/* FIDO2 PIN & store stubs mirroring pin.c retry/auth_blocked semantics */

bool fido2_pin_is_set(const Fido2PinState* state) {
    return state && state->pin_set;
}

uint8_t fido2_pin_get_retries(const Fido2PinState* state) {
    return state ? state->pin_retries : 0;
}

uint8_t fido2_pin_verify_plaintext(Fido2PinState* state, const char* store_dir, const char* pin) {
    UNUSED(store_dir);
    g_mock.verify_calls++;
    if(!state || !pin) return FIDO2_ERR_INVALID_PARAMETER;
    if(!state->pin_set) return FIDO2_ERR_PIN_NOT_SET;
    if(state->pin_retries == 0) return FIDO2_ERR_PIN_BLOCKED;
    if(state->auth_blocked) return FIDO2_ERR_PIN_AUTH_BLOCKED;

    if(strcmp(pin, g_mock.expected_pin) == 0) {
        state->pin_retries = FIDO2_PIN_RETRIES_MAX;
        state->consecutive_mismatches = 0;
        return FIDO2_OK;
    }

    if(state->pin_retries > 0) state->pin_retries--;
    state->consecutive_mismatches++;
    if(state->pin_retries == 0) return FIDO2_ERR_PIN_BLOCKED;
    if(state->consecutive_mismatches >= 3) {
        state->auth_blocked = true;
        return FIDO2_ERR_PIN_AUTH_BLOCKED;
    }
    return FIDO2_ERR_PIN_INVALID;
}

uint8_t fido2_pin_set_plaintext(Fido2PinState* state, const char* store_dir, const char* pin) {
    UNUSED(store_dir);
    snprintf(g_mock.expected_pin, sizeof(g_mock.expected_pin), "%s", pin ? pin : "");
    if(state) {
        state->pin_set = true;
        state->pin_retries = FIDO2_PIN_RETRIES_MAX;
        state->consecutive_mismatches = 0;
        state->auth_blocked = false;
    }
    return FIDO2_OK;
}

bool fido2_uv_pin_is_set(const Fido2PinState* state) {
    return state && state->uv_pin_set;
}

uint8_t fido2_uv_pin_get_retries(const Fido2PinState* state) {
    return state ? state->uv_pin_retries : 0;
}

uint8_t fido2_engine_get_min_pin_length(const Fido2Engine* engine) {
    UNUSED(engine);
    return FIDO2_MIN_PIN_LENGTH;
}

bool fido2_engine_get_always_uv(const Fido2Engine* engine) {
    return engine && engine->state.always_uv;
}

bool fido2_engine_set_always_uv(Fido2Engine* engine, bool always_uv) {
    if(!engine) return false;
    engine->state.always_uv = always_uv;
    return true;
}

bool fido2_engine_get_warning_seen(const Fido2Engine* engine) {
    UNUSED(engine);
    return g_mock.warning_seen;
}

bool fido2_engine_wipe_and_reset(Fido2Engine* engine) {
    g_mock.wipe_calls++;
    if(engine) {
        engine->store.count = 0;
        engine->pin.pin_set = false;
        engine->pin.pin_retries = FIDO2_PIN_RETRIES_MAX;
        engine->pin.consecutive_mismatches = 0;
        engine->pin.auth_blocked = false;
    }
    return true;
}

bool u2f_reset_legacy_key(U2fData* instance) {
    UNUSED(instance);
    g_mock.legacy_reset_calls++;
    return true;
}

bool passkey_store_load_by_index(
    const Fido2CredentialStore* store,
    const char* dir,
    size_t index,
    Fido2CredentialRecord* out_record) {
    UNUSED(dir);
    if(!store || index >= store->count) return false;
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
    g_mock.delete_calls++;
    if(!store || index >= store->count) return false;
    for(size_t i = index + 1; i < store->count; i++) {
        store->entries[i - 1] = store->entries[i];
    }
    store->count--;
    return true;
}

/* Fixture & helpers */

typedef struct {
    U2fApp app;
    Widget widget;
    TextInput text_input;
    U2fView u2f_view;
    Submenu submenu;
    DialogEx dialog;
    ViewDispatcher vd;
    SceneManager sm;
    NotificationApp notif;
    Fido2Engine engine;
} TestFixture;

static void fixture_init(TestFixture* f, bool pin_set) {
    memset(f, 0, sizeof(*f));
    memset(&g_mock, 0, sizeof(g_mock));
    snprintf(g_mock.expected_pin, sizeof(g_mock.expected_pin), "123456");
    g_mock.warning_seen = true;

    f->vd.app = &f->app;
    f->sm.app = &f->app;
    f->app.widget = &f->widget;
    f->app.text_input = &f->text_input;
    f->app.u2f_view = &f->u2f_view;
    f->app.submenu = &f->submenu;
    f->app.dialog = &f->dialog;
    f->app.view_dispatcher = &f->vd;
    f->app.scene_manager = &f->sm;
    f->app.notifications = &f->notif;
    f->app.fido2_engine = &f->engine;
    f->app.u2f_ready = true;
    f->app.usb_connected = true;

    snprintf(f->engine.store_dir, sizeof(f->engine.store_dir), "/ext/u2f/passkeys");
    f->engine.pin.pin_set = pin_set;
    f->engine.pin.pin_retries = FIDO2_PIN_RETRIES_MAX;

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
    snprintf(
        f->engine.store.entries[1].user_name,
        sizeof(f->engine.store.entries[1].user_name),
        "bob@example.com");
    f->engine.store.entries[1].resident_key = true;
    f->engine.store.entries[1].cred_protect = 2;

    scene_manager_next_scene(&f->sm, U2fSceneMain);
    scene_manager_next_scene(&f->sm, U2fSceneMenu);
    assert(scene_manager_get_current_scene(&f->sm) == U2fSceneMenu);
}

static void submit_text_input(TestFixture* f, const char* text) {
    assert(f->vd.current_view == U2fAppViewTextInput);
    assert(f->text_input.callback != NULL);
    assert(f->text_input.text_buffer != NULL);
    snprintf(f->text_input.text_buffer, f->text_input.text_buffer_size, "%s", text);
    f->text_input.callback(f->text_input.callback_ctx);
}

static void select_menu_item(TestFixture* f, uint32_t item_id) {
    assert(scene_manager_get_current_scene(&f->sm) == U2fSceneMenu);
    for(size_t i = 0; i < f->submenu.count; i++) {
        if(f->submenu.items[i].index == item_id) {
            assert(f->submenu.items[i].callback != NULL);
            f->submenu.items[i].callback(f->submenu.items[i].callback_ctx, item_id);
            return;
        }
    }
    assert(false);
}

/* Tests */

static void test_pin_gate_protects_passkeys_and_caches_unlock_for_session(void) {
    TestFixture f;
    fixture_init(&f, true);

    // Selecting Passkeys opens U2fScenePinGate and does NOT expose any rp_id or user_name
    select_menu_item(&f, MenuPasskeys);
    assert(scene_manager_get_current_scene(&f.sm) == U2fScenePinGate);
    assert(f.vd.current_view == U2fAppViewTextInput);
    assert(!f.app.management_unlocked);
    assert(!submenu_contains_substring(&f.submenu, "github.com"));
    assert(!submenu_contains_substring(&f.submenu, "alice@example.com"));

    // Pressing Back cancels without unlocking or exposing credentials
    assert(scene_manager_handle_back_event(&f.sm));
    assert(scene_manager_get_current_scene(&f.sm) == U2fSceneMenu);
    assert(!f.app.management_unlocked);
    assert(buffer_is_all_zero(f.app.pin_input_buf, sizeof(f.app.pin_input_buf)));

    // Open Passkeys again and submit valid PIN -> unlocks, clears buffer, opens U2fScenePasskeys
    select_menu_item(&f, MenuPasskeys);
    assert(scene_manager_get_current_scene(&f.sm) == U2fScenePinGate);
    submit_text_input(&f, "123456");

    assert(f.app.management_unlocked);
    assert(buffer_is_all_zero(f.app.pin_input_buf, sizeof(f.app.pin_input_buf)));
    assert(scene_manager_get_current_scene(&f.sm) == U2fScenePasskeys);
    assert(submenu_contains_substring(&f.submenu, "github.com"));
    assert(submenu_contains_substring(&f.submenu, "gitlab.com"));
    assert(g_mock.verify_calls == 1);

    // Inspect and delete first passkey without another PIN prompt
    assert(f.submenu.count > 0);
    assert(f.submenu.items[0].callback != NULL);
    f.submenu.items[0].callback(f.submenu.items[0].callback_ctx, f.submenu.items[0].index);
    assert(scene_manager_get_current_scene(&f.sm) == U2fScenePasskeyDetail);
    f.widget.right_button_cb(GuiButtonTypeRight, InputTypeShort, f.widget.right_button_ctx);
    assert(scene_manager_get_current_scene(&f.sm) == U2fScenePasskeyDelete);
    f.dialog.callback(DialogExResultRight, f.dialog.context);
    assert(g_mock.delete_calls == 1);
    assert(f.engine.store.count == 1);
    assert(scene_manager_get_current_scene(&f.sm) == U2fScenePasskeys);

    // Back from U2fScenePasskeys returns to U2fSceneMenu (not U2fScenePinGate)
    assert(scene_manager_handle_back_event(&f.sm));
    assert(scene_manager_get_current_scene(&f.sm) == U2fSceneMenu);
    assert(f.app.management_unlocked);

    // Re-entering Passkeys and Delete all passkeys in same menu session skips PIN gate
    select_menu_item(&f, MenuPasskeys);
    assert(scene_manager_get_current_scene(&f.sm) == U2fScenePasskeys);
    assert(scene_manager_handle_back_event(&f.sm));
    assert(scene_manager_get_current_scene(&f.sm) == U2fSceneMenu);

    select_menu_item(&f, MenuDeletePasskeys);
    assert(scene_manager_get_current_scene(&f.sm) == U2fSceneReset);
    assert(f.app.reset_mode == U2fResetModePasskeys);
    assert(g_mock.verify_calls == 1);
}

static void test_pin_gate_protects_delete_all_passkeys_and_resets_after_wipe(void) {
    TestFixture f;
    fixture_init(&f, true);

    // Selecting Delete all passkeys opens U2fScenePinGate, not U2fSceneReset
    select_menu_item(&f, MenuDeletePasskeys);
    assert(scene_manager_get_current_scene(&f.sm) == U2fScenePinGate);
    assert(f.vd.current_view == U2fAppViewTextInput);
    assert(g_mock.wipe_calls == 0);

    // Valid PIN transitions directly to U2fSceneReset
    submit_text_input(&f, "123456");
    assert(f.app.management_unlocked);
    assert(scene_manager_get_current_scene(&f.sm) == U2fSceneReset);
    assert(f.vd.current_view == U2fAppViewDialog);

    // Confirm two-step wipe -> clears management_unlocked and returns to U2fSceneMenu
    f.dialog.callback(DialogExResultRight, f.dialog.context);
    assert(g_mock.wipe_calls == 0);
    f.dialog.callback(DialogExResultRight, f.dialog.context);
    assert(g_mock.wipe_calls == 1);
    assert(!f.app.management_unlocked);
    assert(scene_manager_get_current_scene(&f.sm) == U2fSceneMenu);
}

static void test_unlock_resets_on_main_scene_and_usb_disconnect(void) {
    TestFixture f;
    fixture_init(&f, true);

    // Unlock via Passkeys
    select_menu_item(&f, MenuPasskeys);
    submit_text_input(&f, "123456");
    assert(f.app.management_unlocked);
    assert(scene_manager_handle_back_event(&f.sm));
    assert(scene_manager_get_current_scene(&f.sm) == U2fSceneMenu);

    // Returning to U2fSceneMain clears management_unlocked
    assert(scene_manager_handle_back_event(&f.sm));
    assert(scene_manager_get_current_scene(&f.sm) == U2fSceneMain);
    assert(!f.app.management_unlocked);

    // Re-entering menu -> Passkeys requires PIN again
    scene_manager_next_scene(&f.sm, U2fSceneMenu);
    select_menu_item(&f, MenuPasskeys);
    assert(scene_manager_get_current_scene(&f.sm) == U2fScenePinGate);
    submit_text_input(&f, "123456");
    assert(f.app.management_unlocked);

    // Disconnect event on U2fSceneMain also clears management_unlocked
    assert(scene_manager_handle_back_event(&f.sm));
    assert(scene_manager_handle_back_event(&f.sm));
    assert(scene_manager_get_current_scene(&f.sm) == U2fSceneMain);
    f.app.management_unlocked = true;
    assert(scene_manager_handle_custom_event(&f.sm, U2fCustomEventDisconnect));
    assert(!f.app.management_unlocked);
    assert(!f.app.usb_connected);
}

static void test_wrong_pin_retries_auth_blocked_and_lockout_recovery(void) {
    TestFixture f;
    fixture_init(&f, true);

    select_menu_item(&f, MenuPasskeys);
    assert(scene_manager_get_current_scene(&f.sm) == U2fScenePinGate);

    // 1st wrong PIN -> 7 retries left, Retry button shown, buffer zeroed
    submit_text_input(&f, "000000");
    assert(!f.app.management_unlocked);
    assert(buffer_is_all_zero(f.app.pin_input_buf, sizeof(f.app.pin_input_buf)));
    assert(f.engine.pin.pin_retries == 7);
    assert(f.vd.current_view == U2fAppViewWidget);
    assert(strstr(f.widget.scroll_text, "Wrong PIN!") != NULL);
    assert(strstr(f.widget.scroll_text, "7 / 8") != NULL);
    assert(f.widget.has_right_button);
    assert(strcmp(f.widget.right_button_text, "Retry") == 0);

    // Retry -> 2nd wrong PIN -> 6 retries left
    f.widget.right_button_cb(GuiButtonTypeRight, InputTypeShort, f.widget.right_button_ctx);
    submit_text_input(&f, "000000");
    assert(f.engine.pin.pin_retries == 6);
    assert(strstr(f.widget.scroll_text, "6 / 8") != NULL);
    assert(f.widget.has_right_button);

    // Retry -> 3rd consecutive wrong PIN -> FIDO2_ERR_PIN_AUTH_BLOCKED, no Retry button
    f.widget.right_button_cb(GuiButtonTypeRight, InputTypeShort, f.widget.right_button_ctx);
    submit_text_input(&f, "000000");
    assert(f.engine.pin.pin_retries == 5);
    assert(f.engine.pin.auth_blocked);
    assert(strstr(f.widget.scroll_text, "Auth blocked!") != NULL);
    assert(strstr(f.widget.scroll_text, "Reconnect USB") != NULL);
    assert(!f.widget.has_right_button);

    // Re-entering U2fScenePinGate while still auth_blocked shows Auth blocked immediately
    assert(scene_manager_handle_back_event(&f.sm));
    select_menu_item(&f, MenuPasskeys);
    assert(scene_manager_get_current_scene(&f.sm) == U2fScenePinGate);
    assert(f.vd.current_view == U2fAppViewWidget);
    assert(strstr(f.widget.scroll_text, "Auth blocked!") != NULL);

    // Simulate USB reconnect clearing auth_blocked, and drive retries to 0 -> FIDO2_ERR_PIN_BLOCKED
    assert(scene_manager_handle_back_event(&f.sm));
    f.engine.pin.auth_blocked = false;
    f.engine.pin.consecutive_mismatches = 0;
    f.engine.pin.pin_retries = 1;

    select_menu_item(&f, MenuPasskeys);
    submit_text_input(&f, "000000");
    assert(f.engine.pin.pin_retries == 0);
    assert(!f.app.management_unlocked);
    assert(strstr(f.widget.scroll_text, "FIDO2 PIN: LOCKED") != NULL);
    assert(strstr(f.widget.scroll_text, "0 / 8") != NULL);
    assert(f.widget.has_right_button);
    assert(strcmp(f.widget.right_button_text, "Reset") == 0);

    // Pressing Reset from locked gate reaches U2fSceneReset
    f.widget.right_button_cb(GuiButtonTypeRight, InputTypeShort, f.widget.right_button_ctx);
    assert(scene_manager_get_current_scene(&f.sm) == U2fSceneReset);
    assert(f.app.reset_mode == U2fResetModePasskeys);
}

static void test_recovery_flows_bypass_pin_gate(void) {
    // 1) Locked PIN recovery from U2fScenePin (0 retries) reaches U2fSceneReset directly
    TestFixture f;
    fixture_init(&f, true);
    f.engine.pin.pin_retries = 0;

    select_menu_item(&f, MenuPin);
    assert(scene_manager_get_current_scene(&f.sm) == U2fScenePin);
    assert(f.widget.has_right_button);
    assert(strcmp(f.widget.right_button_text, "Reset") == 0);
    f.widget.right_button_cb(GuiButtonTypeRight, InputTypeShort, f.widget.right_button_ctx);
    assert(scene_manager_get_current_scene(&f.sm) == U2fSceneReset);
    assert(f.app.reset_mode == U2fResetModePasskeys);

    // 2) Rollback recovery from U2fSceneError reaches U2fSceneReset directly
    fixture_init(&f, true);
    f.app.error = U2fAppErrorRollback;
    scene_manager_next_scene(&f.sm, U2fSceneError);
    assert(scene_manager_get_current_scene(&f.sm) == U2fSceneError);
    assert(f.widget.has_right_button);
    assert(strcmp(f.widget.right_button_text, "Reset") == 0);
    f.widget.right_button_cb(GuiButtonTypeRight, InputTypeShort, f.widget.right_button_ctx);
    assert(scene_manager_get_current_scene(&f.sm) == U2fSceneReset);
    assert(f.app.reset_mode == U2fResetModePasskeys);
}

static void test_no_pin_and_legacy_u2f_reset_bypass_gate(void) {
    // When no FIDO2 PIN is set, Passkeys and Delete all passkeys open directly
    TestFixture f;
    fixture_init(&f, false);

    select_menu_item(&f, MenuPasskeys);
    assert(scene_manager_get_current_scene(&f.sm) == U2fScenePasskeys);
    assert(submenu_contains_substring(&f.submenu, "github.com"));
    assert(scene_manager_handle_back_event(&f.sm));

    select_menu_item(&f, MenuDeletePasskeys);
    assert(scene_manager_get_current_scene(&f.sm) == U2fSceneReset);
    assert(f.app.reset_mode == U2fResetModePasskeys);
    assert(g_mock.verify_calls == 0);

    // MenuResetLegacyU2f opens U2fSceneReset directly even when a FIDO2 PIN is configured
    fixture_init(&f, true);
    select_menu_item(&f, MenuResetLegacyU2f);
    assert(scene_manager_get_current_scene(&f.sm) == U2fSceneReset);
    assert(f.app.reset_mode == U2fResetModeLegacyKey);
    assert(!f.app.management_unlocked);
    assert(g_mock.verify_calls == 0);
}

int main(void) {
    test_pin_gate_protects_passkeys_and_caches_unlock_for_session();
    test_pin_gate_protects_delete_all_passkeys_and_resets_after_wipe();
    test_unlock_resets_on_main_scene_and_usb_disconnect();
    test_wrong_pin_retries_auth_blocked_and_lockout_recovery();
    test_recovery_flows_bypass_pin_gate();
    test_no_pin_and_legacy_u2f_reset_bypass_gate();
    puts("u2f_pin_gate: ok");
    return 0;
}
