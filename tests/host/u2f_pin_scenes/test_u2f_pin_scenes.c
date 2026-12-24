// Host regression test for U2F PIN confirmation, lockout reset shortcuts,
// PIN error mapping, and Require PIN menu toggle.

#include "u2f_scene_pin.c"
#include "u2f_scene_uv_pin.c"
#include "u2f_scene_menu.c"
#include "u2f_scene_reset.c"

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
    char uv_title[48];
    char uv_subtitle[48];
    char uv_back_hint[16];
    uint8_t uv_retries;
    bool uv_retry_warning;
    char next_uv_seq[16];
    unsigned clear_uv_seq_calls;
};

#define SUBMENU_MAX_ITEMS 16

typedef struct {
    char label[48];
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

#define SCENE_STACK_MAX 16

struct SceneManager {
    U2fApp* app;
    uint32_t stack[SCENE_STACK_MAX];
    size_t depth;
    uint32_t scene_state[U2fSceneNum];
};

struct NotificationApp {
    unsigned success_count;
    unsigned error_count;
};

const NotificationSequence sequence_success = {.name = "success"};
const NotificationSequence sequence_error = {.name = "error"};

static struct {
    uint8_t pin_verify_result;
    uint8_t pin_set_result;
    unsigned pin_set_calls;
    char last_pin_set[68];

    uint8_t uv_verify_result;
    uint8_t uv_set_result;
    unsigned uv_set_calls;
    char last_uv_set[68];
    unsigned uv_clear_calls;

    unsigned wipe_calls;
    bool warning_seen;
} g_mock;

static bool buffer_is_all_zero(const char* buf, size_t len) {
    for(size_t i = 0; i < len; i++) {
        if(buf[i] != 0) return false;
    }
    return true;
}

static void dispatch_scene_on_enter(U2fApp* app, uint32_t scene_id) {
    if(scene_id == U2fSceneMenu) {
        u2f_scene_menu_on_enter(app);
    } else if(scene_id == U2fScenePin) {
        u2f_scene_pin_on_enter(app);
    } else if(scene_id == U2fSceneUvPin) {
        u2f_scene_uv_pin_on_enter(app);
    } else if(scene_id == U2fSceneReset) {
        u2f_scene_reset_on_enter(app);
    }
}

static bool dispatch_scene_on_event(U2fApp* app, uint32_t scene_id, SceneManagerEvent event) {
    if(scene_id == U2fSceneMenu) {
        return u2f_scene_menu_on_event(app, event);
    } else if(scene_id == U2fScenePin) {
        return u2f_scene_pin_on_event(app, event);
    } else if(scene_id == U2fSceneUvPin) {
        return u2f_scene_uv_pin_on_event(app, event);
    } else if(scene_id == U2fSceneReset) {
        return u2f_scene_reset_on_event(app, event);
    }
    return false;
}

static void dispatch_scene_on_exit(U2fApp* app, uint32_t scene_id) {
    if(scene_id == U2fSceneMenu) {
        u2f_scene_menu_on_exit(app);
    } else if(scene_id == U2fScenePin) {
        u2f_scene_pin_on_exit(app);
    } else if(scene_id == U2fSceneUvPin) {
        u2f_scene_uv_pin_on_exit(app);
    } else if(scene_id == U2fSceneReset) {
        u2f_scene_reset_on_exit(app);
    }
}

/* GUI module stubs */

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

void u2f_view_set_uv_prompt(
    U2fView* u2f,
    const char* title,
    const char* rp_id,
    uint8_t retries_left,
    bool retry_warning,
    const char* back_hint) {
    snprintf(u2f->uv_title, sizeof(u2f->uv_title), "%s", title ? title : "");
    snprintf(u2f->uv_subtitle, sizeof(u2f->uv_subtitle), "%s", rp_id ? rp_id : "");
    snprintf(
        u2f->uv_back_hint,
        sizeof(u2f->uv_back_hint),
        "%s",
        (back_hint && back_hint[0]) ? back_hint : "Deny");
    u2f->uv_retries = retries_left;
    u2f->uv_retry_warning = retry_warning;
}

void u2f_view_get_uv_seq(U2fView* u2f, char* out_seq, size_t cap) {
    memset(out_seq, 0, cap);
    strncpy(out_seq, u2f->next_uv_seq, cap - 1);
    memset(u2f->next_uv_seq, 0, sizeof(u2f->next_uv_seq));
}

void u2f_view_clear_uv_seq(U2fView* u2f) {
    if(!u2f) return;
    u2f->clear_uv_seq_calls++;
    memset(u2f->next_uv_seq, 0, sizeof(u2f->next_uv_seq));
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
    submenu->change_label_calls++;
    for(size_t i = 0; i < submenu->count; i++) {
        if(submenu->items[i].index == index) {
            snprintf(
                submenu->items[i].label, sizeof(submenu->items[i].label), "%s", label ? label : "");
            return;
        }
    }
    assert(false && "submenu_change_item_label: index not found");
}

void submenu_set_selected_item(Submenu* submenu, uint32_t index) {
    submenu->selected_index = index;
}

uint32_t submenu_get_selected_item(Submenu* submenu) {
    return submenu->selected_index;
}

static const char* submenu_find_label(const Submenu* submenu, uint32_t index) {
    for(size_t i = 0; i < submenu->count; i++) {
        if(submenu->items[i].index == index) return submenu->items[i].label;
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

void notification_message(NotificationApp* app, const NotificationSequence* sequence) {
    if(sequence == &sequence_success) {
        app->success_count++;
    } else if(sequence == &sequence_error) {
        app->error_count++;
    }
}

/* FIDO2 engine / PIN stubs */

bool fido2_pin_is_set(const Fido2PinState* state) {
    return state && state->pin_set;
}

uint8_t fido2_pin_get_retries(const Fido2PinState* state) {
    return state ? state->pin_retries : 0;
}

uint8_t fido2_pin_verify_plaintext(Fido2PinState* state, const char* store_dir, const char* pin) {
    UNUSED(store_dir);
    UNUSED(pin);
    if(g_mock.pin_verify_result == FIDO2_ERR_PIN_BLOCKED && state) {
        state->pin_retries = 0;
    }
    return g_mock.pin_verify_result;
}

uint8_t fido2_pin_set_plaintext(Fido2PinState* state, const char* store_dir, const char* pin) {
    UNUSED(store_dir);
    g_mock.pin_set_calls++;
    snprintf(g_mock.last_pin_set, sizeof(g_mock.last_pin_set), "%s", pin ? pin : "");
    if(g_mock.pin_set_result == FIDO2_OK && state) {
        state->pin_set = true;
        state->pin_retries = FIDO2_PIN_RETRIES_MAX;
    }
    return g_mock.pin_set_result;
}

bool fido2_uv_pin_is_set(const Fido2PinState* state) {
    return state && state->uv_pin_set;
}

uint8_t fido2_uv_pin_get_retries(const Fido2PinState* state) {
    return state ? state->uv_pin_retries : 0;
}

uint8_t fido2_uv_pin_verify(Fido2PinState* state, const char* store_dir, const char* seq) {
    UNUSED(store_dir);
    UNUSED(seq);
    if(g_mock.uv_verify_result == FIDO2_ERR_UV_BLOCKED && state) {
        state->uv_pin_retries = 0;
    }
    return g_mock.uv_verify_result;
}

uint8_t fido2_uv_pin_set(Fido2PinState* state, const char* store_dir, const char* seq) {
    UNUSED(store_dir);
    g_mock.uv_set_calls++;
    snprintf(g_mock.last_uv_set, sizeof(g_mock.last_uv_set), "%s", seq ? seq : "");
    if(g_mock.uv_set_result == FIDO2_OK && state) {
        state->uv_pin_set = true;
        state->uv_pin_retries = FIDO2_UV_PIN_RETRIES_MAX;
    }
    return g_mock.uv_set_result;
}

bool fido2_uv_pin_clear(Fido2PinState* state, const char* store_dir) {
    UNUSED(store_dir);
    g_mock.uv_clear_calls++;
    if(state) {
        state->uv_pin_set = false;
        state->uv_pin_retries = FIDO2_UV_PIN_RETRIES_MAX;
    }
    return true;
}

uint8_t fido2_engine_get_min_pin_length(const Fido2Engine* engine) {
    if(!engine || engine->state.min_pin_length < FIDO2_MIN_PIN_LENGTH) {
        return FIDO2_MIN_PIN_LENGTH;
    }
    return engine->state.min_pin_length;
}

bool fido2_engine_get_always_uv(const Fido2Engine* engine) {
    return engine && engine->state.always_uv;
}

bool fido2_engine_set_always_uv(Fido2Engine* engine, bool always_uv) {
    if(!engine) return false;
    if(always_uv && !fido2_pin_is_set(&engine->pin) && !fido2_uv_pin_is_set(&engine->pin)) {
        return false;
    }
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
        engine->pin.pin_set = false;
        engine->pin.pin_retries = FIDO2_PIN_RETRIES_MAX;
        engine->pin.uv_pin_set = false;
        engine->pin.uv_pin_retries = FIDO2_UV_PIN_RETRIES_MAX;
    }
    return true;
}

bool u2f_reset_legacy_key(U2fData* instance) {
    UNUSED(instance);
    return true;
}

/* Fixture */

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

static void fixture_init(TestFixture* f) {
    memset(f, 0, sizeof(*f));
    memset(&g_mock, 0, sizeof(g_mock));
    g_mock.pin_verify_result = FIDO2_OK;
    g_mock.pin_set_result = FIDO2_OK;
    g_mock.uv_verify_result = FIDO2_OK;
    g_mock.uv_set_result = FIDO2_OK;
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

    snprintf(f->engine.store_dir, sizeof(f->engine.store_dir), "/ext/u2f/passkeys");
    f->engine.pin.pin_retries = FIDO2_PIN_RETRIES_MAX;
    f->engine.pin.uv_pin_retries = FIDO2_UV_PIN_RETRIES_MAX;

    f->sm.stack[0] = U2fSceneMenu;
    f->sm.depth = 1;
}

static void submit_text_input(TestFixture* f, const char* text) {
    assert(f->vd.current_view == U2fAppViewTextInput);
    assert(f->text_input.callback != NULL);
    assert(f->text_input.text_buffer != NULL);
    snprintf(f->text_input.text_buffer, f->text_input.text_buffer_size, "%s", text);
    f->text_input.callback(f->text_input.callback_ctx);
}

static void submit_uv_seq(TestFixture* f, const char* seq) {
    assert(f->vd.current_view == U2fAppViewMain);
    assert(f->u2f_view.callback != NULL);
    snprintf(f->u2f_view.next_uv_seq, sizeof(f->u2f_view.next_uv_seq), "%s", seq);
    f->u2f_view.callback(U2fViewActionUvSubmit, f->u2f_view.callback_ctx);
}

/* Tests */

static void test_fido2_pin_two_step_confirm_and_mismatch(void) {
    TestFixture f;
    fixture_init(&f);
    scene_manager_next_scene(&f.sm, U2fScenePin);

    assert(f.widget.has_right_button);
    assert(strcmp(f.widget.right_button_text, "Set PIN") == 0);

    // Start setting PIN -> enters PinStageEnterNew
    f.widget.right_button_cb(GuiButtonTypeRight, InputTypeShort, f.widget.right_button_ctx);
    assert(f.app.pin_stage == PinStageEnterNew);
    assert(f.vd.current_view == U2fAppViewTextInput);

    // First entry must NOT save yet; must move to PinStageConfirmNew with cleared input buffer
    submit_text_input(&f, "123456");
    assert(g_mock.pin_set_calls == 0);
    assert(f.app.pin_stage == PinStageConfirmNew);
    assert(f.vd.current_view == U2fAppViewTextInput);
    assert(strcmp(f.text_input.header, "Confirm new PIN") == 0);
    // Plaintext must never be pre-filled in the text input buffer during confirmation
    assert(f.app.pin_input_buf[0] == '\0');
    assert(strstr(f.text_input.header, "123456") == NULL);

    // Mismatched confirmation -> clears both buffers, returns to PinStageEnterNew, does NOT save
    submit_text_input(&f, "654321");
    assert(g_mock.pin_set_calls == 0);
    assert(f.app.pin_stage == PinStageEnterNew);
    assert(f.vd.current_view == U2fAppViewTextInput);
    assert(strstr(f.text_input.header, "Mismatch") != NULL);
    assert(buffer_is_all_zero(f.app.pin_input_buf, sizeof(f.app.pin_input_buf)));
    assert(buffer_is_all_zero(f.app.pin_confirm_buf, sizeof(f.app.pin_confirm_buf)));

    // Enter matching PIN twice -> saves and zeroes both buffers
    submit_text_input(&f, "987654");
    assert(f.app.pin_stage == PinStageConfirmNew);
    assert(g_mock.pin_set_calls == 0);

    submit_text_input(&f, "987654");
    assert(g_mock.pin_set_calls == 1);
    assert(strcmp(g_mock.last_pin_set, "987654") == 0);
    assert(f.app.pin_stage == PinStageInfo);
    assert(f.vd.current_view == U2fAppViewWidget);
    assert(strstr(f.widget.scroll_text, "PIN saved!") != NULL);
    assert(buffer_is_all_zero(f.app.pin_input_buf, sizeof(f.app.pin_input_buf)));
    assert(buffer_is_all_zero(f.app.pin_confirm_buf, sizeof(f.app.pin_confirm_buf)));
}

static void test_fido2_pin_cancel_and_exit_zero_buffers(void) {
    TestFixture f;
    fixture_init(&f);
    scene_manager_next_scene(&f.sm, U2fScenePin);

    // Enter first pass, then press Back to cancel during confirmation
    f.widget.right_button_cb(GuiButtonTypeRight, InputTypeShort, f.widget.right_button_ctx);
    submit_text_input(&f, "secret99");
    assert(f.app.pin_stage == PinStageConfirmNew);
    assert(strcmp(f.app.pin_confirm_buf, "secret99") == 0);

    assert(scene_manager_handle_back_event(&f.sm));
    assert(scene_manager_get_current_scene(&f.sm) == U2fScenePin);
    assert(f.app.pin_stage == PinStageInfo);
    assert(g_mock.pin_set_calls == 0);
    assert(buffer_is_all_zero(f.app.pin_input_buf, sizeof(f.app.pin_input_buf)));
    assert(buffer_is_all_zero(f.app.pin_confirm_buf, sizeof(f.app.pin_confirm_buf)));

    // Direct scene exit while confirm buffer is populated also zeroes both buffers
    f.widget.right_button_cb(GuiButtonTypeRight, InputTypeShort, f.widget.right_button_ctx);
    submit_text_input(&f, "secret88");
    assert(f.app.pin_stage == PinStageConfirmNew);
    scene_manager_previous_scene(&f.sm);
    assert(buffer_is_all_zero(f.app.pin_input_buf, sizeof(f.app.pin_input_buf)));
    assert(buffer_is_all_zero(f.app.pin_confirm_buf, sizeof(f.app.pin_confirm_buf)));
}

static void test_fido2_pin_lockout_reset_and_error_mapping(void) {
    TestFixture f;
    fixture_init(&f);
    f.engine.pin.pin_set = true;
    f.engine.pin.pin_retries = 5;
    scene_manager_next_scene(&f.sm, U2fScenePin);

    // Auth blocked -> distinct USB reconnect message
    g_mock.pin_verify_result = FIDO2_ERR_PIN_AUTH_BLOCKED;
    f.widget.right_button_cb(GuiButtonTypeRight, InputTypeShort, f.widget.right_button_ctx);
    submit_text_input(&f, "wrong");
    assert(f.app.pin_stage == PinStageInfo);
    assert(strstr(f.widget.scroll_text, "Wrong PIN!") == NULL);
    assert(strstr(f.widget.scroll_text, "Reconnect USB") != NULL);
    assert(f.widget.has_right_button);
    assert(strcmp(f.widget.right_button_text, "Change") == 0);

    // Blocked (0 retries) -> distinct locked message, Change hidden, Reset shown
    g_mock.pin_verify_result = FIDO2_ERR_PIN_BLOCKED;
    f.widget.right_button_cb(GuiButtonTypeRight, InputTypeShort, f.widget.right_button_ctx);
    submit_text_input(&f, "wrong");
    assert(f.app.pin_stage == PinStageInfo);
    assert(strstr(f.widget.scroll_text, "Wrong PIN!") == NULL);
    assert(strstr(f.widget.scroll_text, "FIDO2 PIN: LOCKED") != NULL);
    assert(strstr(f.widget.scroll_text, "Delete all passkeys") != NULL);
    assert(f.widget.has_right_button);
    assert(strcmp(f.widget.right_button_text, "Reset") == 0);

    // Pressing Reset opens U2fSceneReset in U2fResetModePasskeys (two-step dialog)
    f.widget.right_button_cb(GuiButtonTypeRight, InputTypeShort, f.widget.right_button_ctx);
    assert(scene_manager_get_current_scene(&f.sm) == U2fSceneReset);
    assert(f.app.reset_mode == U2fResetModePasskeys);
    assert(f.vd.current_view == U2fAppViewDialog);
    assert(strcmp(f.dialog.header, "Delete all passkeys?") == 0);
    assert(g_mock.wipe_calls == 0);

    // Step 1 -> Step 2 (must not wipe on single click)
    f.dialog.callback(DialogExResultRight, f.dialog.context);
    assert(g_mock.wipe_calls == 0);
    assert(strcmp(f.dialog.header, "Are you sure?") == 0);

    // Step 2 -> wipes and returns to U2fScenePin (now Not set)
    f.dialog.callback(DialogExResultRight, f.dialog.context);
    assert(g_mock.wipe_calls == 1);
    assert(scene_manager_get_current_scene(&f.sm) == U2fScenePin);
    assert(strstr(f.widget.scroll_text, "FIDO2 PIN: Not set") != NULL);
}

static void test_uv_pin_two_step_confirm_mismatch_and_cancel(void) {
    TestFixture f;
    fixture_init(&f);
    scene_manager_next_scene(&f.sm, U2fSceneUvPin);

    assert(f.widget.has_right_button);
    assert(strcmp(f.widget.right_button_text, "Set PIN") == 0);

    // Start setting Device UV PIN -> UvPinStageEnterNew
    f.widget.right_button_cb(GuiButtonTypeRight, InputTypeShort, f.widget.right_button_ctx);
    assert(f.app.pin_stage == UvPinStageEnterNew);

    // First sequence -> UvPinStageConfirmNew, does NOT save yet
    submit_uv_seq(&f, "UDLR");
    assert(g_mock.uv_set_calls == 0);
    assert(f.app.pin_stage == UvPinStageConfirmNew);
    assert(strcmp(f.u2f_view.uv_title, "Confirm Device PIN") == 0);
    assert(strstr(f.u2f_view.uv_title, "UDLR") == NULL);
    assert(strstr(f.u2f_view.uv_subtitle, "UDLR") == NULL);
    assert(buffer_is_all_zero(f.app.pin_input_buf, sizeof(f.app.pin_input_buf)));

    // Mismatched second sequence -> clears both buffers, returns to UvPinStageEnterNew
    submit_uv_seq(&f, "RLDU");
    assert(g_mock.uv_set_calls == 0);
    assert(f.app.pin_stage == UvPinStageEnterNew);
    assert(strstr(f.u2f_view.uv_subtitle, "match") != NULL);
    assert(buffer_is_all_zero(f.app.pin_input_buf, sizeof(f.app.pin_input_buf)));
    assert(buffer_is_all_zero(f.app.pin_confirm_buf, sizeof(f.app.pin_confirm_buf)));

    // Cancel during confirmation -> clears buffers and returns to info screen
    submit_uv_seq(&f, "UUDD");
    assert(f.app.pin_stage == UvPinStageConfirmNew);
    f.u2f_view.callback(U2fViewActionBack, f.u2f_view.callback_ctx);
    assert(f.app.pin_stage == UvPinStageInfo);
    assert(g_mock.uv_set_calls == 0);
    assert(buffer_is_all_zero(f.app.pin_input_buf, sizeof(f.app.pin_input_buf)));
    assert(buffer_is_all_zero(f.app.pin_confirm_buf, sizeof(f.app.pin_confirm_buf)));

    // Matching sequence twice -> saves and zeroes buffers
    f.widget.right_button_cb(GuiButtonTypeRight, InputTypeShort, f.widget.right_button_ctx);
    submit_uv_seq(&f, "UDLRO");
    assert(f.app.pin_stage == UvPinStageConfirmNew);
    submit_uv_seq(&f, "UDLRO");
    assert(g_mock.uv_set_calls == 1);
    assert(strcmp(g_mock.last_uv_set, "UDLRO") == 0);
    assert(f.app.pin_stage == UvPinStageInfo);
    assert(strstr(f.widget.scroll_text, "Device PIN saved!") != NULL);
    assert(buffer_is_all_zero(f.app.pin_input_buf, sizeof(f.app.pin_input_buf)));
    assert(buffer_is_all_zero(f.app.pin_confirm_buf, sizeof(f.app.pin_confirm_buf)));
}

static void test_uv_pin_lockout_hides_clear_change_and_opens_reset(void) {
    TestFixture f;
    fixture_init(&f);
    f.engine.pin.uv_pin_set = true;
    f.engine.pin.uv_pin_retries = 0;
    scene_manager_next_scene(&f.sm, U2fSceneUvPin);

    assert(!f.widget.has_left_button);
    assert(f.widget.has_right_button);
    assert(strcmp(f.widget.right_button_text, "Reset") == 0);
    assert(strstr(f.widget.scroll_text, "Device UV PIN: LOCKED") != NULL);
    assert(strstr(f.widget.scroll_text, "Delete all passkeys") != NULL);

    f.widget.right_button_cb(GuiButtonTypeRight, InputTypeShort, f.widget.right_button_ctx);
    assert(scene_manager_get_current_scene(&f.sm) == U2fSceneReset);
    assert(f.app.reset_mode == U2fResetModePasskeys);
    assert(g_mock.wipe_calls == 0);
}

static void test_menu_require_pin_label_and_focus_preservation(void) {
    TestFixture f;
    fixture_init(&f);
    f.engine.pin.pin_set = true;
    f.engine.state.always_uv = false;

    u2f_scene_menu_on_enter(&f.app);
    const char* label = submenu_find_label(&f.submenu, MenuAlwaysUv);
    assert(label != NULL);
    assert(strcmp(label, "Require PIN: OFF") == 0);

    // Move cursor to MenuAlwaysUv and toggle it (with PIN configured)
    submenu_set_selected_item(&f.submenu, MenuAlwaysUv);
    unsigned resets_before = f.submenu.reset_count;

    SceneManagerEvent toggle_evt = {
        .type = SceneManagerEventTypeCustom,
        .event = MenuEvtAlwaysUv,
    };
    assert(u2f_scene_menu_on_event(&f.app, toggle_evt));
    assert(f.engine.state.always_uv == true);
    assert(f.submenu.reset_count == resets_before);
    assert(submenu_get_selected_item(&f.submenu) == MenuAlwaysUv);
    assert(strcmp(submenu_find_label(&f.submenu, MenuAlwaysUv), "Require PIN: ON") == 0);

    // Toggle back to OFF
    assert(u2f_scene_menu_on_event(&f.app, toggle_evt));
    assert(f.engine.state.always_uv == false);
    assert(f.submenu.reset_count == resets_before);
    assert(submenu_get_selected_item(&f.submenu) == MenuAlwaysUv);
    assert(strcmp(submenu_find_label(&f.submenu, MenuAlwaysUv), "Require PIN: OFF") == 0);
}

static void test_require_pin_redirects_to_setup_and_enables_on_save(void) {
    TestFixture f;
    fixture_init(&f);
    f.engine.state.always_uv = false;

    u2f_scene_menu_on_enter(&f.app);
    assert(scene_manager_handle_custom_event(&f.sm, MenuEvtAlwaysUv));

    // Must redirect to U2fScenePin instead of enabling always_uv
    assert(scene_manager_get_current_scene(&f.sm) == U2fScenePin);
    assert(f.app.pending_always_uv == true);
    assert(f.engine.state.always_uv == false);
    assert(strstr(f.widget.scroll_text, "Require PIN") != NULL);

    // Complete PIN setup -> enables always_uv and clears pending flag
    f.widget.right_button_cb(GuiButtonTypeRight, InputTypeShort, f.widget.right_button_ctx);
    submit_text_input(&f, "246810");
    submit_text_input(&f, "246810");
    assert(g_mock.pin_set_calls == 1);
    assert(f.engine.state.always_uv == true);
    assert(f.app.pending_always_uv == false);
    assert(strstr(f.widget.scroll_text, "Require PIN: ON") != NULL);

    // Return to menu -> Require PIN: ON with cursor restored to MenuAlwaysUv
    assert(scene_manager_handle_back_event(&f.sm));
    assert(scene_manager_get_current_scene(&f.sm) == U2fSceneMenu);
    assert(submenu_get_selected_item(&f.submenu) == MenuAlwaysUv);
    assert(strcmp(submenu_find_label(&f.submenu, MenuAlwaysUv), "Require PIN: ON") == 0);
}

static void test_require_pin_redirect_cancel_leaves_always_uv_off(void) {
    TestFixture f;
    fixture_init(&f);
    f.engine.state.always_uv = false;

    u2f_scene_menu_on_enter(&f.app);
    assert(scene_manager_handle_custom_event(&f.sm, MenuEvtAlwaysUv));
    assert(scene_manager_get_current_scene(&f.sm) == U2fScenePin);
    assert(f.app.pending_always_uv == true);

    // Start entering PIN, press Back to return to PinStageInfo, then Back to exit to menu
    f.widget.right_button_cb(GuiButtonTypeRight, InputTypeShort, f.widget.right_button_ctx);
    assert(scene_manager_handle_back_event(&f.sm));
    assert(scene_manager_get_current_scene(&f.sm) == U2fScenePin);
    assert(f.app.pin_stage == PinStageInfo);

    assert(scene_manager_handle_back_event(&f.sm));
    assert(scene_manager_get_current_scene(&f.sm) == U2fSceneMenu);
    assert(f.app.pending_always_uv == false);
    assert(f.engine.state.always_uv == false);
    assert(submenu_get_selected_item(&f.submenu) == MenuAlwaysUv);
    assert(strcmp(submenu_find_label(&f.submenu, MenuAlwaysUv), "Require PIN: OFF") == 0);

    // Later manual PIN setup must NOT enable always_uv
    assert(scene_manager_handle_custom_event(&f.sm, MenuEvtPin));
    f.widget.right_button_cb(GuiButtonTypeRight, InputTypeShort, f.widget.right_button_ctx);
    submit_text_input(&f, "135790");
    submit_text_input(&f, "135790");
    assert(g_mock.pin_set_calls == 1);
    assert(f.engine.state.always_uv == false);
    assert(strstr(f.widget.scroll_text, "Require PIN: ON") == NULL);
}

static void test_uv_pin_clear_disables_always_uv_when_no_fido2_pin(void) {
    TestFixture f;
    fixture_init(&f);
    f.engine.pin.uv_pin_set = true;
    f.engine.pin.pin_set = false;
    f.engine.state.always_uv = true;

    scene_manager_next_scene(&f.sm, U2fSceneUvPin);
    assert(f.widget.has_left_button);
    assert(strcmp(f.widget.left_button_text, "Clear") == 0);

    f.widget.left_button_cb(GuiButtonTypeLeft, InputTypeShort, f.widget.left_button_ctx);
    assert(f.app.pin_stage == UvPinStageVerifyClear);
    assert(strcmp(f.u2f_view.uv_back_hint, "Cancel") == 0);

    submit_uv_seq(&f, "UDLR");
    assert(g_mock.uv_clear_calls == 1);
    assert(!f.engine.pin.uv_pin_set);
    assert(!f.engine.state.always_uv);
    assert(strstr(f.widget.scroll_text, "Require PIN: OFF") != NULL);

    // When FIDO2 PIN is set, clearing Device PIN keeps always_uv ON
    fixture_init(&f);
    f.engine.pin.uv_pin_set = true;
    f.engine.pin.pin_set = true;
    f.engine.state.always_uv = true;

    scene_manager_next_scene(&f.sm, U2fSceneUvPin);
    f.widget.left_button_cb(GuiButtonTypeLeft, InputTypeShort, f.widget.left_button_ctx);
    submit_uv_seq(&f, "UDLR");
    assert(g_mock.uv_clear_calls == 1);
    assert(!f.engine.pin.uv_pin_set);
    assert(f.engine.state.always_uv == true);
    assert(strstr(f.widget.scroll_text, "Require PIN: OFF") == NULL);
}

static void test_fido2_pin_dynamic_min_length_copy(void) {
    TestFixture f;
    fixture_init(&f);
    f.engine.state.min_pin_length = 8;

    scene_manager_next_scene(&f.sm, U2fScenePin);
    assert(strstr(f.widget.scroll_text, "Min 8 characters.") != NULL);

    // New PIN header uses dynamic minimum length
    f.widget.right_button_cb(GuiButtonTypeRight, InputTypeShort, f.widget.right_button_ctx);
    assert(strcmp(f.text_input.header, "Enter new PIN (8+ chars)") == 0);
    assert(f.text_input.min_len == 8);

    // Change PIN path also uses dynamic minimum length
    submit_text_input(&f, "12345678");
    submit_text_input(&f, "12345678");
    assert(f.engine.pin.pin_set == true);

    f.widget.right_button_cb(GuiButtonTypeRight, InputTypeShort, f.widget.right_button_ctx);
    submit_text_input(&f, "12345678");
    assert(f.app.pin_stage == PinStageEnterNew);
    assert(strcmp(f.text_input.header, "Enter new PIN (8+ chars)") == 0);
    assert(f.text_input.min_len == 8);
}

static void test_uv_pin_scene_back_event_returns_to_info_and_clears_buffers(void) {
    TestFixture f;
    fixture_init(&f);
    scene_manager_next_scene(&f.sm, U2fSceneUvPin);

    // Start setup -> verify Cancel back hint
    f.widget.right_button_cb(GuiButtonTypeRight, InputTypeShort, f.widget.right_button_ctx);
    assert(f.app.pin_stage == UvPinStageEnterNew);
    assert(strcmp(f.u2f_view.uv_back_hint, "Cancel") == 0);

    // Move to confirm stage so pin_confirm_buf is populated
    submit_uv_seq(&f, "UUDD");
    assert(f.app.pin_stage == UvPinStageConfirmNew);
    assert(strcmp(f.app.pin_confirm_buf, "UUDD") == 0);
    snprintf(f.u2f_view.next_uv_seq, sizeof(f.u2f_view.next_uv_seq), "LR");
    unsigned clears_before = f.u2f_view.clear_uv_seq_calls;

    // SceneManagerEventTypeBack during PIN entry returns to UvPinStageInfo, not menu
    assert(scene_manager_handle_back_event(&f.sm));
    assert(scene_manager_get_current_scene(&f.sm) == U2fSceneUvPin);
    assert(f.app.pin_stage == UvPinStageInfo);
    assert(f.vd.current_view == U2fAppViewWidget);
    assert(f.u2f_view.clear_uv_seq_calls > clears_before);
    assert(buffer_is_all_zero(f.app.pin_input_buf, sizeof(f.app.pin_input_buf)));
    assert(buffer_is_all_zero(f.app.pin_confirm_buf, sizeof(f.app.pin_confirm_buf)));
    assert(buffer_is_all_zero(f.u2f_view.next_uv_seq, sizeof(f.u2f_view.next_uv_seq)));

    // Second Back from UvPinStageInfo exits back to U2fSceneMenu
    assert(scene_manager_handle_back_event(&f.sm));
    assert(scene_manager_get_current_scene(&f.sm) == U2fSceneMenu);
}

static void test_menu_restores_selected_item_on_return(void) {
    TestFixture f;
    fixture_init(&f);
    u2f_scene_menu_on_enter(&f.app);

    assert(scene_manager_handle_custom_event(&f.sm, MenuEvtUvPin));
    assert(scene_manager_get_current_scene(&f.sm) == U2fSceneUvPin);

    assert(scene_manager_handle_back_event(&f.sm));
    assert(scene_manager_get_current_scene(&f.sm) == U2fSceneMenu);
    assert(submenu_get_selected_item(&f.submenu) == MenuUvPin);

    assert(scene_manager_handle_custom_event(&f.sm, MenuEvtDeletePasskeys));
    assert(scene_manager_get_current_scene(&f.sm) == U2fSceneReset);

    assert(scene_manager_handle_back_event(&f.sm));
    assert(scene_manager_get_current_scene(&f.sm) == U2fSceneMenu);
    assert(submenu_get_selected_item(&f.submenu) == MenuDeletePasskeys);
}

int main(void) {
    test_fido2_pin_two_step_confirm_and_mismatch();
    test_fido2_pin_cancel_and_exit_zero_buffers();
    test_fido2_pin_lockout_reset_and_error_mapping();
    test_uv_pin_two_step_confirm_mismatch_and_cancel();
    test_uv_pin_lockout_hides_clear_change_and_opens_reset();
    test_menu_require_pin_label_and_focus_preservation();
    test_require_pin_redirects_to_setup_and_enables_on_save();
    test_require_pin_redirect_cancel_leaves_always_uv_off();
    test_uv_pin_clear_disables_always_uv_when_no_fido2_pin();
    test_fido2_pin_dynamic_min_length_copy();
    test_uv_pin_scene_back_event_returns_to_info_and_clears_buffers();
    test_menu_restores_selected_item_on_return();
    puts("u2f_pin_scenes: ok");
    return 0;
}
