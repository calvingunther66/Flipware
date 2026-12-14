#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ctap/core/approval.h"
#include "ctap/dispatch.h"
#include "pin/client_pin/internal.h"
#include "pin/protocol.h"
#include "u2f/adapter.h"
#include "u2f/apdu_internal.h"
#include "u2f/status.h"
#include "zerofido_app_i.h"
#include "zerofido_ui.h"
#include "zerofido_ui_i.h"

/* ---------- Host test state & hooks ---------- */

static bool g_rtc_locked = false;
static uint32_t g_tick = 1000;
static int g_wipe_called = 0;
static int g_u2f_confirm_called = 0;
static int g_u2f_msg_parse_called = 0;
static int g_ui_wait_called = 0;

typedef bool (*TestWaitHook)(ZerofidoApp* app, bool* approved);
static TestWaitHook g_wait_hook = NULL;

static SubmenuItemCallback g_last_settings_cb = NULL;
static void* g_last_settings_ctx = NULL;
static uint32_t g_last_settings_index = 0;

struct ViewDispatcher {
    View* views[ZfViewCount];
    View* current_view;
    void* event_ctx;
    ViewDispatcherNavigationEventCallback nav_cb;
    ViewDispatcherCustomEventCallback custom_cb;
    ViewDispatcherTickEventCallback tick_cb;
};

struct Submenu {
    View* view;
};

struct TextInput {
    View* view;
};

struct U2fData {
    int dummy;
};

void test_set_rtc_lock_flag(bool locked) {
    g_rtc_locked = locked;
}

bool furi_hal_rtc_is_flag_set(FuriHalRtcFlag flag) {
    return flag == FuriHalRtcFlagLock ? g_rtc_locked : false;
}

/* ---------- Minimal Furi / GUI stubs ---------- */

FuriStatus furi_mutex_acquire(FuriMutex* mutex, uint32_t timeout) {
    UNUSED(mutex);
    UNUSED(timeout);
    return FuriStatusOk;
}

FuriStatus furi_mutex_release(FuriMutex* mutex) {
    UNUSED(mutex);
    return FuriStatusOk;
}

FuriStatus furi_semaphore_acquire(FuriSemaphore* sem, uint32_t timeout) {
    UNUSED(sem);
    UNUSED(timeout);
    return FuriStatusErrorTimeout;
}

FuriStatus furi_semaphore_release(FuriSemaphore* sem) {
    UNUSED(sem);
    return FuriStatusOk;
}

uint32_t furi_get_tick(void) {
    return g_tick;
}

FuriThreadId furi_thread_get_current_id(void) {
    return (FuriThreadId)(uintptr_t)0x1234U;
}

FuriString* furi_string_alloc(void) {
    return calloc(1, sizeof(FuriString));
}

void furi_string_free(FuriString* str) {
    free(str);
}

void furi_string_set(FuriString* str, const char* cstr) {
    if(!str) return;
    strncpy(str->buf, cstr ? cstr : "", sizeof(str->buf) - 1);
    str->buf[sizeof(str->buf) - 1] = '\0';
}

const char* furi_string_get_cstr(const FuriString* str) {
    return str ? str->buf : "";
}

void canvas_clear(Canvas* canvas) {
    UNUSED(canvas);
}

void canvas_set_color(Canvas* canvas, Color color) {
    UNUSED(canvas);
    UNUSED(color);
}

void canvas_set_font(Canvas* canvas, Font font) {
    UNUSED(canvas);
    UNUSED(font);
}

void canvas_draw_str(Canvas* canvas, int32_t x, int32_t y, const char* str) {
    UNUSED(canvas);
    UNUSED(x);
    UNUSED(y);
    UNUSED(str);
}

void canvas_draw_str_aligned(
    Canvas* canvas,
    int32_t x,
    int32_t y,
    Align horizontal,
    Align vertical,
    const char* str) {
    UNUSED(canvas);
    UNUSED(x);
    UNUSED(y);
    UNUSED(horizontal);
    UNUSED(vertical);
    UNUSED(str);
}

void canvas_draw_line(Canvas* canvas, int32_t x1, int32_t y1, int32_t x2, int32_t y2) {
    UNUSED(canvas);
    UNUSED(x1);
    UNUSED(y1);
    UNUSED(x2);
    UNUSED(y2);
}

void elements_multiline_text_aligned(
    Canvas* canvas,
    int32_t x,
    int32_t y,
    Align horizontal,
    Align vertical,
    const char* text) {
    UNUSED(canvas);
    UNUSED(x);
    UNUSED(y);
    UNUSED(horizontal);
    UNUSED(vertical);
    UNUSED(text);
}

void elements_button_left(Canvas* canvas, const char* str) {
    UNUSED(canvas);
    UNUSED(str);
}

void elements_button_center(Canvas* canvas, const char* str) {
    UNUSED(canvas);
    UNUSED(str);
}

void elements_button_right(Canvas* canvas, const char* str) {
    UNUSED(canvas);
    UNUSED(str);
}

void elements_slightly_rounded_box(
    Canvas* canvas,
    int32_t x,
    int32_t y,
    size_t width,
    size_t height) {
    UNUSED(canvas);
    UNUSED(x);
    UNUSED(y);
    UNUSED(width);
    UNUSED(height);
}

void elements_scrollbar_pos(
    Canvas* canvas,
    int32_t x,
    int32_t y,
    int32_t height,
    size_t pos,
    size_t total) {
    UNUSED(canvas);
    UNUSED(x);
    UNUSED(y);
    UNUSED(height);
    UNUSED(pos);
    UNUSED(total);
}

void elements_scrollable_text_line(
    Canvas* canvas,
    int32_t x,
    int32_t y,
    size_t width,
    FuriString* string,
    size_t scroll,
    bool ellipsis) {
    UNUSED(canvas);
    UNUSED(x);
    UNUSED(y);
    UNUSED(width);
    UNUSED(string);
    UNUSED(scroll);
    UNUSED(ellipsis);
}

View* view_alloc(void) {
    return calloc(1, sizeof(View));
}

void view_free(View* view) {
    if(!view) return;
    free(view->model);
    free(view);
}

void view_allocate_model(View* view, ViewModelType type, size_t size) {
    UNUSED(type);
    free(view->model);
    view->model = calloc(1, size);
    view->model_size = size;
}

void view_set_context(View* view, void* context) {
    view->context = context;
}

void view_set_draw_callback(View* view, ViewDrawCallback callback) {
    view->draw_callback = callback;
}

void view_set_input_callback(View* view, ViewInputCallback callback) {
    view->input_callback = callback;
}

void view_set_previous_callback(View* view, ViewNavigationCallback callback) {
    view->previous_callback = callback;
}

void* view_get_model(View* view) {
    return view->model;
}

void view_commit_model(View* view, bool update) {
    UNUSED(view);
    UNUSED(update);
}

ViewDispatcher* view_dispatcher_alloc(void) {
    return calloc(1, sizeof(ViewDispatcher));
}

void view_dispatcher_free(ViewDispatcher* vd) {
    free(vd);
}

void view_dispatcher_set_event_callback_context(ViewDispatcher* vd, void* context) {
    vd->event_ctx = context;
}

void view_dispatcher_set_navigation_event_callback(
    ViewDispatcher* vd,
    ViewDispatcherNavigationEventCallback callback) {
    vd->nav_cb = callback;
}

void view_dispatcher_set_custom_event_callback(
    ViewDispatcher* vd,
    ViewDispatcherCustomEventCallback callback) {
    vd->custom_cb = callback;
}

void view_dispatcher_set_tick_event_callback(
    ViewDispatcher* vd,
    ViewDispatcherTickEventCallback callback,
    uint32_t tick_period) {
    UNUSED(tick_period);
    vd->tick_cb = callback;
}

void view_dispatcher_attach_to_gui(ViewDispatcher* vd, Gui* gui, ViewDispatcherType type) {
    UNUSED(vd);
    UNUSED(gui);
    UNUSED(type);
}

void view_dispatcher_add_view(ViewDispatcher* vd, uint32_t view_id, View* view) {
    assert(view_id < ZfViewCount);
    vd->views[view_id] = view;
}

void view_dispatcher_remove_view(ViewDispatcher* vd, uint32_t view_id) {
    assert(view_id < ZfViewCount);
    if(vd->current_view == vd->views[view_id]) {
        vd->current_view = NULL;
    }
    vd->views[view_id] = NULL;
}

void view_dispatcher_switch_to_view(ViewDispatcher* vd, uint32_t view_id) {
    assert(view_id < ZfViewCount);
    vd->current_view = vd->views[view_id];
}

void view_dispatcher_send_custom_event(ViewDispatcher* vd, uint32_t event) {
    if(vd->custom_cb) {
        vd->custom_cb(vd->event_ctx, event);
    }
}

void view_dispatcher_stop(ViewDispatcher* vd) {
    UNUSED(vd);
}

Submenu* submenu_alloc(void) {
    Submenu* sm = calloc(1, sizeof(Submenu));
    sm->view = view_alloc();
    return sm;
}

void submenu_free(Submenu* sm) {
    if(!sm) return;
    view_free(sm->view);
    free(sm);
}

View* submenu_get_view(Submenu* sm) {
    return sm->view;
}

void submenu_reset(Submenu* sm) {
    UNUSED(sm);
}

void submenu_set_header(Submenu* sm, const char* header) {
    UNUSED(sm);
    UNUSED(header);
}

void submenu_add_item(
    Submenu* sm,
    const char* label,
    uint32_t index,
    SubmenuItemCallback callback,
    void* callback_context) {
    UNUSED(sm);
    if(label && strcmp(label, "Reset app data") == 0) {
        g_last_settings_cb = callback;
        g_last_settings_ctx = callback_context;
        g_last_settings_index = index;
    }
}

void submenu_set_selected_item(Submenu* sm, uint32_t index) {
    UNUSED(sm);
    UNUSED(index);
}

TextInput* text_input_alloc(void) {
    TextInput* ti = calloc(1, sizeof(TextInput));
    ti->view = view_alloc();
    return ti;
}

void text_input_free(TextInput* ti) {
    if(!ti) return;
    view_free(ti->view);
    free(ti);
}

View* text_input_get_view(TextInput* ti) {
    return ti->view;
}

void text_input_reset(TextInput* ti) {
    UNUSED(ti);
}

void text_input_set_header_text(TextInput* ti, const char* text) {
    UNUSED(ti);
    UNUSED(text);
}

void text_input_set_minimum_length(TextInput* ti, size_t minimum_length) {
    UNUSED(ti);
    UNUSED(minimum_length);
}

void text_input_set_validator(
    TextInput* ti,
    TextInputValidatorCallback callback,
    void* callback_context) {
    UNUSED(ti);
    UNUSED(callback);
    UNUSED(callback_context);
}

void text_input_set_result_callback(
    TextInput* ti,
    TextInputCallback callback,
    void* callback_context,
    char* text_buffer,
    size_t text_buffer_size,
    bool clear_default_text) {
    UNUSED(ti);
    UNUSED(callback);
    UNUSED(callback_context);
    UNUSED(text_buffer);
    UNUSED(text_buffer_size);
    UNUSED(clear_default_text);
}

/* ---------- ZeroFIDO subsystem stubs for link isolation ---------- */

void zerofido_notify_prompt(ZerofidoApp* app) {
    UNUSED(app);
}
void zerofido_notify_success(ZerofidoApp* app) {
    UNUSED(app);
}
void zerofido_notify_error(ZerofidoApp* app) {
    UNUSED(app);
}
void zerofido_notify_reset(ZerofidoApp* app) {
    UNUSED(app);
}
void zerofido_notify_wink(ZerofidoApp* app) {
    UNUSED(app);
}

void zerofido_ui_status_bind_view(ZerofidoApp* app) {
    view_set_context(app->status_view, app);
}
void zerofido_ui_status_redraw(ZerofidoApp* app) {
    UNUSED(app);
}
void zerofido_ui_apply_transport_connected(ZerofidoApp* app, bool connected) {
    UNUSED(app);
    UNUSED(connected);
}
void zerofido_ui_refresh_status(ZerofidoApp* app) {
    UNUSED(app);
}
void zerofido_ui_refresh_status_line(ZerofidoApp* app) {
    UNUSED(app);
}
void zerofido_ui_refresh_credentials_status(ZerofidoApp* app) {
    UNUSED(app);
}
void zerofido_ui_set_status(ZerofidoApp* app, const char* text) {
    UNUSED(app);
    UNUSED(text);
}

void zf_transport_notify_interaction_changed(ZerofidoApp* app) {
    UNUSED(app);
}
void zf_transport_stop(ZerofidoApp* app) {
    UNUSED(app);
}
bool zf_transport_wait_for_interaction(
    ZerofidoApp* app,
    ZfTransportSessionId current_session_id,
    bool* approved) {
    UNUSED(current_session_id);
    g_ui_wait_called++;
    if(g_wait_hook) {
        return g_wait_hook(app, approved);
    }
    if(approved) *approved = false;
    return false;
}

bool zf_app_lifecycle_startup_pending(ZerofidoApp* app) {
    UNUSED(app);
    return false;
}
void zf_runtime_config_refresh_capabilities(ZerofidoApp* app) {
    UNUSED(app);
}
void zf_runtime_get_effective_capabilities(const ZerofidoApp* app, ZfResolvedCapabilities* out) {
    UNUSED(app);
    memset(out, 0, sizeof(*out));
    out->u2f_enabled = true;
}

void zf_crypto_secure_zero(void* ptr, size_t len) {
    if(ptr && len) memset(ptr, 0, len);
}
bool zf_crypto_constant_time_equal(const uint8_t* a, const uint8_t* b, size_t len) {
    return memcmp(a, b, len) == 0;
}

bool zerofido_pin_is_set(const ZfClientPinState* state) {
    return state && state->pin_set;
}
bool zerofido_pin_is_auth_blocked(const ZfClientPinState* state) {
    return state && state->pin_auth_blocked;
}
uint8_t zerofido_pin_set_plaintext(Storage* s, ZfClientPinState* st, const char* p) {
    UNUSED(s);
    UNUSED(st);
    UNUSED(p);
    return ZF_CTAP_SUCCESS;
}
uint8_t zerofido_pin_verify_plaintext(Storage* s, ZfClientPinState* st, const char* p) {
    UNUSED(s);
    UNUSED(st);
    UNUSED(p);
    return ZF_CTAP_SUCCESS;
}
uint8_t zerofido_pin_replace_plaintext(Storage* s, ZfClientPinState* st, const char* p) {
    UNUSED(s);
    UNUSED(st);
    UNUSED(p);
    return ZF_CTAP_SUCCESS;
}
bool zerofido_pin_clear(Storage* s, ZfClientPinState* st) {
    UNUSED(s);
    UNUSED(st);
    return true;
}
bool zerofido_pin_resume_auth_attempts(Storage* s, ZfClientPinState* st) {
    UNUSED(s);
    UNUSED(st);
    return true;
}
uint8_t zerofido_pin_handle_command_with_session(
    ZerofidoApp* app,
    ZfTransportSessionId session_id,
    const uint8_t* data,
    size_t data_len,
    uint8_t* out,
    size_t out_capacity,
    size_t* out_len) {
    UNUSED(app);
    UNUSED(session_id);
    UNUSED(data);
    UNUSED(data_len);
    UNUSED(out);
    UNUSED(out_capacity);
    *out_len = 0;
    return ZF_CTAP_SUCCESS;
}

bool zf_pin_protocol_supported(uint64_t proto) {
    return proto == ZF_PIN_PROTOCOL_V1 || proto == ZF_PIN_PROTOCOL_V2;
}
bool zf_pin_new_pin_enc_length_is_valid(size_t len) {
    return len >= 64U;
}
bool zf_pin_protocol_derive_keys(
    const ZfClientPinState* state,
    uint64_t pin_protocol,
    const uint8_t platform_x[ZF_PUBLIC_KEY_LEN],
    const uint8_t platform_y[ZF_PUBLIC_KEY_LEN],
    uint8_t out_keys[ZF_PIN_PROTOCOL_KEYS_LEN]) {
    UNUSED(state);
    UNUSED(pin_protocol);
    UNUSED(platform_x);
    UNUSED(platform_y);
    memset(out_keys, 0, ZF_PIN_PROTOCOL_KEYS_LEN);
    return true;
}
uint8_t* zf_pin_protocol_hmac_key(uint8_t keys[ZF_PIN_PROTOCOL_KEYS_LEN]) {
    return keys;
}
uint8_t* zf_pin_protocol_aes_key(uint8_t keys[ZF_PIN_PROTOCOL_KEYS_LEN]) {
    return keys + 32U;
}
bool zf_pin_protocol_hmac_matches(
    ZfHmacSha256Scratch* scratch,
    uint64_t pin_protocol,
    const uint8_t key[32],
    const uint8_t* part1,
    size_t part1_len,
    const uint8_t* part2,
    size_t part2_len,
    const uint8_t* expected,
    size_t expected_len) {
    UNUSED(scratch);
    UNUSED(pin_protocol);
    UNUSED(key);
    UNUSED(part1);
    UNUSED(part1_len);
    UNUSED(part2);
    UNUSED(part2_len);
    UNUSED(expected);
    UNUSED(expected_len);
    return true;
}
bool zf_pin_protocol_decrypt(
    uint64_t pin_protocol,
    uint8_t keys[ZF_PIN_PROTOCOL_KEYS_LEN],
    const uint8_t* in,
    size_t in_len,
    uint8_t* out,
    size_t out_capacity,
    size_t* out_len) {
    UNUSED(pin_protocol);
    UNUSED(keys);
    UNUSED(in);
    UNUSED(in_len);
    UNUSED(out);
    UNUSED(out_capacity);
    *out_len = 0;
    return false;
}
bool zf_pin_protocol_encrypt(
    uint64_t pin_protocol,
    uint8_t keys[ZF_PIN_PROTOCOL_KEYS_LEN],
    const uint8_t* in,
    size_t in_len,
    uint8_t* out,
    size_t out_capacity,
    size_t* out_len) {
    UNUSED(pin_protocol);
    UNUSED(keys);
    UNUSED(in);
    UNUSED(in_len);
    UNUSED(out);
    UNUSED(out_capacity);
    *out_len = 0;
    return false;
}
bool zf_pin_validate_plaintext_block(const uint8_t* plain, size_t len, size_t* pin_len) {
    UNUSED(plain);
    UNUSED(len);
    *pin_len = 0;
    return false;
}
uint8_t zf_pin_apply_plaintext(
    Storage* storage,
    ZfClientPinState* state,
    const uint8_t* plain,
    size_t pin_len,
    bool is_new) {
    UNUSED(storage);
    UNUSED(state);
    UNUSED(plain);
    UNUSED(pin_len);
    UNUSED(is_new);
    return ZF_CTAP_SUCCESS;
}
uint8_t zf_pin_auth_failure(Storage* storage, ZfClientPinState* state) {
    UNUSED(storage);
    UNUSED(state);
    return ZF_CTAP_ERR_PIN_INVALID;
}
uint8_t zf_pin_verify_hash(
    Storage* storage,
    ZfClientPinState* state,
    const uint8_t hash[ZF_PIN_HASH_LEN]) {
    UNUSED(storage);
    UNUSED(state);
    UNUSED(hash);
    return ZF_CTAP_SUCCESS;
}
uint8_t zf_pin_auth_success(Storage* storage, ZfClientPinState* state) {
    UNUSED(storage);
    UNUSED(state);
    return ZF_CTAP_SUCCESS;
}
void zf_pin_refresh_pin_token(uint8_t out[ZF_PIN_TOKEN_LEN]) {
    memset(out, 0xAA, ZF_PIN_TOKEN_LEN);
}
uint8_t zf_client_pin_response_token(
    const uint8_t* encrypted_token,
    size_t encrypted_token_len,
    uint8_t* out,
    size_t out_capacity,
    size_t* out_len) {
    UNUSED(encrypted_token);
    UNUSED(encrypted_token_len);
    UNUSED(out);
    UNUSED(out_capacity);
    *out_len = 0;
    return ZF_CTAP_SUCCESS;
}
void zf_pin_set_token_permissions(
    ZfClientPinState* state,
    uint64_t permissions,
    bool scoped,
    bool local_consent,
    const char* rp_id) {
    UNUSED(state);
    UNUSED(permissions);
    UNUSED(scoped);
    UNUSED(local_consent);
    UNUSED(rp_id);
}
void zf_pin_note_pin_token_issued(ZfClientPinState* state) {
    UNUSED(state);
}

bool zf_store_load_record_for_display_with_buffer(
    Storage* storage,
    const ZfCredentialIndexEntry* entry,
    ZfCredentialRecord* out,
    uint8_t* io_buf,
    size_t io_buf_len) {
    UNUSED(storage);
    UNUSED(entry);
    UNUSED(out);
    UNUSED(io_buf);
    UNUSED(io_buf_len);
    return false;
}
bool zf_store_wipe_app_data(Storage* storage) {
    UNUSED(storage);
    g_wipe_called++;
    return true;
}
void zf_store_clear(ZfCredentialStore* store) {
    if(store) {
        store->count = 0;
    }
}
ZfStoreDeleteResult zf_store_delete_record(
    Storage* storage,
    ZfCredentialStore* store,
    const uint8_t* credential_id,
    size_t credential_id_len) {
    UNUSED(storage);
    UNUSED(store);
    UNUSED(credential_id);
    UNUSED(credential_id_len);
    return ZfStoreDeleteOk;
}

bool zf_ctap_pin_is_set(ZerofidoApp* app) {
    return app && app->pin_state.pin_set;
}
uint8_t zf_ctap_require_empty_payload(size_t request_len) {
    return request_len == 1U ? ZF_CTAP_SUCCESS : ZF_CTAP_ERR_INVALID_LENGTH;
}
uint8_t zf_ctap_dispatch_require_idle(ZerofidoApp* app) {
    UNUSED(app);
    return ZF_CTAP_SUCCESS;
}
bool zf_ctap_begin_maintenance(ZerofidoApp* app) {
    UNUSED(app);
    return true;
}
void zf_ctap_end_maintenance(ZerofidoApp* app) {
    UNUSED(app);
}
void zf_ctap_assertion_queue_clear(ZerofidoApp* app) {
    UNUSED(app);
}
uint8_t zf_ctap_build_get_info_response(
    const ZfResolvedCapabilities* capabilities,
    bool pin_is_set,
    uint8_t* out,
    size_t out_capacity,
    size_t* out_len) {
    UNUSED(capabilities);
    UNUSED(pin_is_set);
    if(out_capacity > 0) out[0] = 0xA0;
    *out_len = 1;
    return ZF_CTAP_SUCCESS;
}
uint8_t zf_ctap_handle_reset(
    ZerofidoApp* app,
    ZfTransportSessionId session_id,
    size_t request_len,
    size_t* out_len) {
    UNUSED(app);
    UNUSED(session_id);
    UNUSED(request_len);
    *out_len = 0;
    return ZF_CTAP_SUCCESS;
}
uint8_t zf_ctap_handle_make_credential(
    ZerofidoApp* app,
    ZfTransportSessionId session_id,
    const uint8_t* data,
    size_t data_len,
    uint8_t* out,
    size_t out_capacity,
    size_t* out_len) {
    UNUSED(app);
    UNUSED(session_id);
    UNUSED(data);
    UNUSED(data_len);
    UNUSED(out);
    UNUSED(out_capacity);
    *out_len = 0;
    return ZF_CTAP_SUCCESS;
}
uint8_t zf_ctap_handle_get_assertion(
    ZerofidoApp* app,
    ZfTransportSessionId session_id,
    const uint8_t* data,
    size_t data_len,
    uint8_t* out,
    size_t out_capacity,
    size_t* out_len) {
    UNUSED(app);
    UNUSED(session_id);
    UNUSED(data);
    UNUSED(data_len);
    UNUSED(out);
    UNUSED(out_capacity);
    *out_len = 0;
    return ZF_CTAP_SUCCESS;
}
uint8_t zf_ctap_assertion_queue_handle_next(
    ZerofidoApp* app,
    ZfTransportSessionId session_id,
    uint8_t* out,
    size_t out_capacity,
    size_t* out_len) {
    UNUSED(app);
    UNUSED(session_id);
    UNUSED(out);
    UNUSED(out_capacity);
    *out_len = 0;
    return ZF_CTAP_SUCCESS;
}

bool u2f_data_check(bool create) {
    UNUSED(create);
    return true;
}
bool u2f_data_cert_check(void) {
    return true;
}
bool u2f_data_cert_key_load(uint8_t* key) {
    memset(key, 0x11, ZF_PRIVATE_KEY_LEN);
    return true;
}
bool u2f_data_cert_key_matches(const uint8_t* key) {
    UNUSED(key);
    return true;
}
bool u2f_data_generate_attestation_assets(void) {
    return true;
}
U2fData* u2f_alloc(void) {
    return calloc(1, sizeof(U2fData));
}
void u2f_free(U2fData* instance) {
    free(instance);
}
bool u2f_init(U2fData* instance) {
    return instance != NULL;
}
void u2f_set_event_callback(U2fData* instance, U2fEvtCallback evt_cb, void* context) {
    UNUSED(instance);
    UNUSED(evt_cb);
    UNUSED(context);
}
void u2f_set_state(U2fData* instance, uint8_t state) {
    UNUSED(instance);
    UNUSED(state);
}
void u2f_confirm_user_present(U2fData* instance) {
    UNUSED(instance);
    g_u2f_confirm_called++;
}
void u2f_clear_user_present(U2fData* instance) {
    UNUSED(instance);
}
uint16_t u2f_msg_parse(U2fData* instance, uint8_t* buf, uint16_t len, uint16_t capacity) {
    UNUSED(instance);
    UNUSED(len);
    g_u2f_msg_parse_called++;
    assert(capacity >= 2);
    buf[0] = 0x90;
    buf[1] = 0x00;
    return 2;
}
void u2f_wink(U2fData* instance) {
    UNUSED(instance);
}

/* ---------- Helper utilities ---------- */

static bool send_input(View* view, InputKey key, InputType type, uint8_t source) {
    InputEvent ev = {0};
    ev.sequence_source = source;
    ev.key = key;
    ev.type = type;
    assert(view && view->input_callback);
    return view->input_callback(&ev, view->context);
}

static void init_test_app(ZerofidoApp* app) {
    memset(app, 0, sizeof(*app));
    app->running = true;
    app->ui_events_enabled = true;
    assert(zerofido_ui_init(app));
}

/* ---------- Test 1: Approval view hardware-only input ---------- */

static bool wait_hook_approval_software_only(ZerofidoApp* app, bool* approved) {
    UNUSED(approved);
    assert(app->approval_view != NULL);
    if(app->approval_view->draw_callback) {
        app->approval_view->draw_callback(NULL, app->approval_view->model);
    }

    /* Software Right, Left, and Back must all be consumed without changing state. */
    assert(
        send_input(
            app->approval_view, InputKeyRight, InputTypeShort, INPUT_SEQUENCE_SOURCE_SOFTWARE) ==
        true);
    assert(app->approval.state == ZfApprovalPending);

    assert(
        send_input(
            app->approval_view, InputKeyLeft, InputTypeShort, INPUT_SEQUENCE_SOURCE_SOFTWARE) ==
        true);
    assert(app->approval.state == ZfApprovalPending);

    assert(
        send_input(
            app->approval_view, InputKeyBack, InputTypeShort, INPUT_SEQUENCE_SOURCE_SOFTWARE) ==
        true);
    assert(app->approval.state == ZfApprovalPending);

    /* Simulate timeout / no hardware input. */
    return false;
}

static bool wait_hook_approval_hardware_approve(ZerofidoApp* app, bool* approved) {
    UNUSED(approved);
    assert(
        send_input(
            app->approval_view, InputKeyRight, InputTypeShort, INPUT_SEQUENCE_SOURCE_HARDWARE) ==
        true);
    assert(app->approval.state == ZfApprovalApproved);
    return true;
}

static bool wait_hook_approval_hardware_deny(ZerofidoApp* app, bool* approved) {
    UNUSED(approved);
    assert(
        send_input(
            app->approval_view, InputKeyLeft, InputTypeShort, INPUT_SEQUENCE_SOURCE_HARDWARE) ==
        true);
    assert(app->approval.state == ZfApprovalDenied);
    return true;
}

static bool wait_hook_approval_hardware_back(ZerofidoApp* app, bool* approved) {
    UNUSED(approved);
    /* Physical Back is unconsumed so ViewDispatcher routes to navigation callback. */
    assert(
        send_input(
            app->approval_view, InputKeyBack, InputTypeShort, INPUT_SEQUENCE_SOURCE_HARDWARE) ==
        false);
    assert(app->approval.state == ZfApprovalPending);
    assert(app->view_dispatcher->nav_cb(app->view_dispatcher->event_ctx) == true);
    assert(app->approval.state == ZfApprovalDenied);
    return true;
}

static void test_approval_view_hardware_input(void) {
    ZerofidoApp app;
    bool approved = true;

    test_set_rtc_lock_flag(false);
    init_test_app(&app);

    g_wait_hook = wait_hook_approval_software_only;
    bool ok = zerofido_ui_request_approval(
        &app, ZfUiProtocolFido2, "MakeCredential", "example.com", "alice", 1, &approved);
    assert(!ok);
    assert(app.approval.state == ZfApprovalPending);

    g_wait_hook = wait_hook_approval_hardware_approve;
    approved = false;
    ok = zerofido_ui_request_approval(
        &app, ZfUiProtocolFido2, "MakeCredential", "example.com", "alice", 1, &approved);
    assert(ok);
    assert(approved);
    assert(app.approval.state == ZfApprovalApproved);

    g_wait_hook = wait_hook_approval_hardware_deny;
    approved = true;
    ok = zerofido_ui_request_approval(
        &app, ZfUiProtocolFido2, "MakeCredential", "example.com", "alice", 1, &approved);
    assert(ok);
    assert(!approved);
    assert(app.approval.state == ZfApprovalDenied);

    g_wait_hook = wait_hook_approval_hardware_back;
    approved = true;
    ok = zerofido_ui_request_approval(
        &app, ZfUiProtocolFido2, "MakeCredential", "example.com", "alice", 1, &approved);
    assert(ok);
    assert(!approved);
    assert(app.approval.state == ZfApprovalDenied);

    g_wait_hook = NULL;
    zerofido_ui_deinit(&app);
}

/* ---------- Test 2: Credentials selection view hardware-only input ---------- */

static bool wait_hook_credentials_selection(ZerofidoApp* app, bool* approved) {
    UNUSED(approved);
    assert(app->credentials_menu != NULL);
    if(app->credentials_menu->draw_callback) {
        app->credentials_menu->draw_callback(NULL, app->credentials_menu->model);
    }

    /* Software Down, Up, Ok, Back must all be consumed without moving or approving. */
    assert(
        send_input(
            app->credentials_menu, InputKeyDown, InputTypeShort, INPUT_SEQUENCE_SOURCE_SOFTWARE) ==
        true);
    assert(
        send_input(
            app->credentials_menu, InputKeyOk, InputTypeShort, INPUT_SEQUENCE_SOURCE_SOFTWARE) ==
        true);
    assert(
        send_input(
            app->credentials_menu, InputKeyBack, InputTypeShort, INPUT_SEQUENCE_SOURCE_SOFTWARE) ==
        true);
    assert(app->approval.state == ZfApprovalPending);

    /* Hardware Down moves from 0 -> 1, then Hardware Ok selects record 1. */
    assert(
        send_input(
            app->credentials_menu, InputKeyDown, InputTypeShort, INPUT_SEQUENCE_SOURCE_HARDWARE) ==
        true);
    assert(app->approval.state == ZfApprovalPending);
    assert(
        send_input(
            app->credentials_menu, InputKeyOk, InputTypeShort, INPUT_SEQUENCE_SOURCE_HARDWARE) ==
        true);
    assert(app->approval.state == ZfApprovalApproved);
    return true;
}

static void test_credentials_menu_hardware_input(void) {
    ZerofidoApp app;
    ZfCredentialIndexEntry records[2];
    uint16_t matches[2] = {0, 1};
    uint32_t selected = UINT32_MAX;

    test_set_rtc_lock_flag(false);
    init_test_app(&app);

    memset(records, 0, sizeof(records));
    records[0].in_use = true;
    strncpy(records[0].rp_id, "example.com", sizeof(records[0].rp_id) - 1);
    strncpy(records[0].user_display_name, "alice", sizeof(records[0].user_display_name) - 1);
    records[1].in_use = true;
    strncpy(records[1].rp_id, "example.com", sizeof(records[1].rp_id) - 1);
    strncpy(records[1].user_display_name, "bob", sizeof(records[1].user_display_name) - 1);
    app.store.records = records;
    app.store.count = 2;

    g_wait_hook = wait_hook_credentials_selection;
    bool ok =
        zerofido_ui_request_assertion_selection(&app, "example.com", matches, 2, 1, &selected);
    assert(ok);
    assert(selected == 1U);

    g_wait_hook = NULL;
    zerofido_ui_deinit(&app);
}

/* ---------- Test 3: PIN/Reset/Delete confirm view hardware-only input ---------- */

static void test_pin_confirm_view_hardware_input(void) {
    ZerofidoApp app;

    test_set_rtc_lock_flag(false);
    g_wipe_called = 0;
    g_last_settings_cb = NULL;
    init_test_app(&app);
    app.startup_reset_available = true;

    /* Open Settings via hardware Right on status view to populate settings_menu callback. */
    assert(
        send_input(
            app.status_view, InputKeyRight, InputTypeShort, INPUT_SEQUENCE_SOURCE_HARDWARE) ==
        true);
    assert(g_last_settings_cb != NULL);

    /* Trigger "Reset app data" which opens ZfViewPinConfirm. */
    g_last_settings_cb(g_last_settings_ctx, g_last_settings_index);
    assert(app.active_view == ZfViewPinConfirm);
    assert(app.pin_confirm_view != NULL);
    if(app.pin_confirm_view->draw_callback) {
        app.pin_confirm_view->draw_callback(NULL, app.pin_confirm_view->model);
    }

    /* Software Ok, Left, Back must all be consumed without wiping or leaving the view. */
    assert(
        send_input(
            app.pin_confirm_view, InputKeyOk, InputTypeShort, INPUT_SEQUENCE_SOURCE_SOFTWARE) ==
        true);
    assert(
        send_input(
            app.pin_confirm_view, InputKeyLeft, InputTypeShort, INPUT_SEQUENCE_SOURCE_SOFTWARE) ==
        true);
    assert(
        send_input(
            app.pin_confirm_view, InputKeyBack, InputTypeShort, INPUT_SEQUENCE_SOURCE_SOFTWARE) ==
        true);
    assert(g_wipe_called == 0);
    assert(app.active_view == ZfViewPinConfirm);

    /* Hardware Left cancels without wiping. */
    assert(
        send_input(
            app.pin_confirm_view, InputKeyLeft, InputTypeShort, INPUT_SEQUENCE_SOURCE_HARDWARE) ==
        true);
    assert(g_wipe_called == 0);
    assert(app.active_view == ZfViewStatus);

    /* Re-open and confirm with hardware Ok. */
    g_last_settings_cb(g_last_settings_ctx, g_last_settings_index);
    assert(app.active_view == ZfViewPinConfirm);
    assert(
        send_input(
            app.pin_confirm_view, InputKeyOk, InputTypeShort, INPUT_SEQUENCE_SOURCE_HARDWARE) ==
        true);
    assert(g_wipe_called == 1);
    assert(app.active_view == ZfViewStatus);

    zerofido_ui_deinit(&app);
}

/* ---------- Test 4: CTAP2, U2F, and ClientPIN lock flag checks ---------- */

static void test_lock_flag_gates_ctap_u2f_and_client_pin(void) {
    ZerofidoApp app;
    ZfResolvedCapabilities caps = {0};
    uint8_t resp[128];
    size_t resp_len = 99;
    uint16_t matches[2] = {0, 1};
    uint32_t selected = 0;

    init_test_app(&app);

    /* Lock device */
    test_set_rtc_lock_flag(true);
    g_ui_wait_called = 0;

    /* CTAP approval & selection helpers must return OPERATION_DENIED without prompting. */
    assert(
        zf_ctap_request_approval(&app, "Register", "example.com", "alice", 1) ==
        ZF_CTAP_ERR_OPERATION_DENIED);
    assert(
        zf_ctap_request_assertion_selection(&app, "example.com", matches, 2, 1, &selected) ==
        ZF_CTAP_ERR_OPERATION_DENIED);
    assert(g_ui_wait_called == 0);

    /* CTAP dispatcher must deny all non-GetInfo commands while locked. */
    const uint8_t blocked_cmds[] = {
        ZfCtapeCmdMakeCredential,
        ZfCtapeCmdGetAssertion,
        ZfCtapeCmdGetNextAssertion,
        ZfCtapeCmdClientPin,
        ZfCtapeCmdReset,
        ZfCtapeCmdSelection,
    };
    for(size_t i = 0; i < COUNT_OF(blocked_cmds); ++i) {
        resp_len = 99;
        assert(
            zf_ctap_dispatch_command(
                &app, &caps, 1, blocked_cmds[i], NULL, 0, resp, sizeof(resp), &resp_len) ==
            ZF_CTAP_ERR_OPERATION_DENIED);
        assert(resp_len == 0);
    }

    /* GetInfo remains allowed while locked. */
    resp_len = 0;
    assert(
        zf_ctap_dispatch_command(
            &app, &caps, 1, ZfCtapeCmdGetInfo, NULL, 0, resp, sizeof(resp), &resp_len) ==
        ZF_CTAP_SUCCESS);
    assert(resp_len == 1);

    /* ClientPIN operations must deny while locked. */
    ZfClientPinState pin_state = {0};
    ZfClientPinRequest pin_req = {0};
    ZfClientPinCommandScratch pin_scratch = {0};
    size_t pin_out_len = 0;
    assert(
        zf_client_pin_handle_set_pin(NULL, &pin_state, &pin_req, &pin_scratch, &pin_out_len) ==
        ZF_CTAP_ERR_OPERATION_DENIED);
    pin_state.pin_set = true;
    pin_state.pin_retries = 8;
    assert(
        zf_client_pin_handle_change_pin(NULL, &pin_state, &pin_req, &pin_scratch, &pin_out_len) ==
        ZF_CTAP_ERR_OPERATION_DENIED);
    assert(
        zf_client_pin_handle_get_pin_token(
            &app,
            NULL,
            &pin_state,
            &pin_req,
            &pin_scratch,
            false,
            true,
            1,
            resp,
            sizeof(resp),
            &pin_out_len) == ZF_CTAP_ERR_OPERATION_DENIED);

    /* U2F adapter: VERSION allowed, REGISTER and AUTHENTICATE denied with 0x6985 while locked. */
    g_u2f_confirm_called = 0;
    g_u2f_msg_parse_called = 0;
    uint8_t u2f_version_req[] = {0x00, U2F_CMD_VERSION, 0x00, 0x00, 0x00, 0x00, 0x00};
    size_t u2f_len = zf_u2f_adapter_handle_msg(
        &app, 1, u2f_version_req, sizeof(u2f_version_req), resp, sizeof(resp));
    assert(u2f_len == 8 && memcmp(resp, "U2F_V2\x90\x00", 8) == 0);

    uint8_t u2f_register_req[7 + 64] = {0};
    u2f_register_req[1] = U2F_CMD_REGISTER;
    u2f_register_req[4] = 0x00;
    u2f_register_req[5] = 0x00;
    u2f_register_req[6] = 64;
    u2f_len = zf_u2f_adapter_handle_msg(
        &app, 1, u2f_register_req, sizeof(u2f_register_req), resp, sizeof(resp));
    assert(u2f_len == 2 && resp[0] == 0x69 && resp[1] == 0x85);
    assert(g_ui_wait_called == 0);
    assert(g_u2f_msg_parse_called == 0);

    uint8_t u2f_auth_req[7 + 66] = {0};
    u2f_auth_req[1] = U2F_CMD_AUTHENTICATE;
    u2f_auth_req[2] = U2fDontEnforce;
    u2f_auth_req[6] = 66;
    u2f_auth_req[7 + 64] = 1;
    u2f_len =
        zf_u2f_adapter_handle_msg(&app, 1, u2f_auth_req, sizeof(u2f_auth_req), resp, sizeof(resp));
    assert(u2f_len == 2 && resp[0] == 0x69 && resp[1] == 0x85);
    assert(g_u2f_msg_parse_called == 0);

    u2f_auth_req[2] = U2fEnforce;
    u2f_len =
        zf_u2f_adapter_handle_msg(&app, 1, u2f_auth_req, sizeof(u2f_auth_req), resp, sizeof(resp));
    assert(u2f_len == 2 && resp[0] == 0x69 && resp[1] == 0x85);
    assert(g_ui_wait_called == 0);
    assert(g_u2f_msg_parse_called == 0);

    /* Unlock device: CTAP approval and U2F REGISTER succeed with hardware approval. */
    test_set_rtc_lock_flag(false);
    g_wait_hook = wait_hook_approval_hardware_approve;
    assert(
        zf_ctap_request_approval(&app, "Register", "example.com", "alice", 1) == ZF_CTAP_SUCCESS);
    assert(g_ui_wait_called == 1);

    u2f_len = zf_u2f_adapter_handle_msg(
        &app, 1, u2f_register_req, sizeof(u2f_register_req), resp, sizeof(resp));
    assert(u2f_len == 2 && resp[0] == 0x90 && resp[1] == 0x00);
    assert(g_u2f_confirm_called == 1);
    assert(g_u2f_msg_parse_called == 1);

    g_wait_hook = NULL;
    zf_u2f_adapter_deinit(&app);
    zerofido_ui_deinit(&app);
}

int main(void) {
    test_approval_view_hardware_input();
    test_credentials_menu_hardware_input();
    test_pin_confirm_view_hardware_input();
    test_lock_flag_gates_ctap_u2f_and_client_pin();
    printf("zerofido_security: all 4 test groups passed\n");
    return 0;
}
