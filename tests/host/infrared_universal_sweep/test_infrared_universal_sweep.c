#include <assert.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <dolphin/dolphin.h>
#include <applications/main/infrared/infrared_app_i.h>
#include <applications/main/infrared/scenes/common/infrared_scene_universal_common.h>

/* ---------------- Mock View / Canvas ---------------- */

struct View {
    void* model;
    size_t model_size;
    ViewDrawCallback draw_cb;
    ViewInputCallback input_cb;
    void* context;
    ViewOrientation orientation;
};

typedef struct {
    int32_t x;
    int32_t y;
    const Icon* icon;
} DrawnIcon;

typedef struct {
    int32_t x;
    int32_t y;
    char text[32];
} DrawnStr;

static struct {
    int32_t frame_x;
    int32_t frame_y;
    size_t frame_w;
    size_t frame_h;
    DrawnIcon icons[16];
    size_t icon_count;
    DrawnStr strs[16];
    size_t str_count;
    char aligned_texts[8][32];
    size_t aligned_count;
} g_canvas;

struct Canvas {
    int unused;
};

void canvas_set_font(Canvas* canvas, Font font) {
    (void)canvas;
    (void)font;
}

void canvas_draw_icon(Canvas* canvas, int32_t x, int32_t y, const Icon* icon) {
    (void)canvas;
    assert(g_canvas.icon_count < 16);
    g_canvas.icons[g_canvas.icon_count++] = (DrawnIcon){.x = x, .y = y, .icon = icon};
}

void canvas_draw_str(Canvas* canvas, int32_t x, int32_t y, const char* str) {
    (void)canvas;
    assert(g_canvas.str_count < 16);
    DrawnStr* dst = &g_canvas.strs[g_canvas.str_count++];
    dst->x = x;
    dst->y = y;
    snprintf(dst->text, sizeof(dst->text), "%s", str);
}

void elements_bold_rounded_frame(Canvas* canvas, int32_t x, int32_t y, size_t width, size_t height) {
    (void)canvas;
    g_canvas.frame_x = x;
    g_canvas.frame_y = y;
    g_canvas.frame_w = width;
    g_canvas.frame_h = height;
}

void elements_multiline_text_aligned(
    Canvas* canvas,
    uint8_t x,
    uint8_t y,
    Align horizontal,
    Align vertical,
    const char* text) {
    (void)canvas;
    (void)x;
    (void)y;
    (void)horizontal;
    (void)vertical;
    assert(g_canvas.aligned_count < 8);
    snprintf(g_canvas.aligned_texts[g_canvas.aligned_count++], 32, "%s", text);
}

void elements_progress_bar(Canvas* canvas, int32_t x, int32_t y, size_t width, float progress) {
    (void)canvas;
    (void)x;
    (void)y;
    (void)width;
    assert(progress >= 0.0f && progress <= 1.0f);
}

View* view_alloc(void) {
    return calloc(1, sizeof(View));
}

void view_free(View* view) {
    free(view->model);
    free(view);
}

void view_allocate_model(View* view, ViewModelType type, size_t size) {
    (void)type;
    view->model = calloc(1, size);
    view->model_size = size;
}

void* view_get_model(View* view) {
    return view->model;
}

void view_commit_model(View* view, bool update) {
    (void)view;
    (void)update;
}

void view_set_draw_callback(View* view, ViewDrawCallback callback) {
    view->draw_cb = callback;
}

void view_set_input_callback(View* view, ViewInputCallback callback) {
    view->input_cb = callback;
}

void view_set_context(View* view, void* context) {
    view->context = context;
}

void view_set_orientation(View* view, ViewOrientation orientation) {
    view->orientation = orientation;
}

/* ---------------- Mock ViewStack / ViewDispatcher / SceneManager ---------------- */

struct ViewStack {
    View* self_view;
    View* views[8];
    size_t count;
};

struct ViewDispatcher {
    uint32_t current_view;
    uint32_t last_custom_event;
    size_t custom_event_count;
};

struct SceneManager {
    uint32_t stack[16];
    size_t depth;
    uint32_t states[InfraredSceneNum];
    void* context;
    size_t prev_scene_calls;
};

static void test_dispatch_on_exit(SceneManager* sm, uint32_t scene_id);
static void test_dispatch_on_enter(SceneManager* sm, uint32_t scene_id);

View* view_stack_get_view(ViewStack* view_stack) {
    return view_stack->self_view;
}

void view_stack_add_view(ViewStack* view_stack, View* view) {
    for(size_t i = 0; i < view_stack->count; i++) {
        assert(view_stack->views[i] != view);
    }
    assert(view_stack->count < 8);
    view_stack->views[view_stack->count++] = view;
}

void view_stack_remove_view(ViewStack* view_stack, View* view) {
    bool found = false;
    for(size_t i = 0; i < view_stack->count; i++) {
        if(view_stack->views[i] == view) {
            for(size_t j = i + 1; j < view_stack->count; j++) {
                view_stack->views[j - 1] = view_stack->views[j];
            }
            view_stack->count--;
            found = true;
            break;
        }
    }
    assert(found);
}

static bool view_stack_contains(const ViewStack* view_stack, const View* view) {
    for(size_t i = 0; i < view_stack->count; i++) {
        if(view_stack->views[i] == view) return true;
    }
    return false;
}

void view_dispatcher_send_custom_event(ViewDispatcher* view_dispatcher, uint32_t event) {
    view_dispatcher->last_custom_event = event;
    view_dispatcher->custom_event_count++;
}

void view_dispatcher_switch_to_view(ViewDispatcher* view_dispatcher, uint32_t view_id) {
    view_dispatcher->current_view = view_id;
}

uint32_t scene_manager_get_current_scene(const SceneManager* sm) {
    assert(sm->depth > 0);
    return sm->stack[sm->depth - 1];
}

uint32_t scene_manager_get_scene_state(const SceneManager* sm, uint32_t scene_id) {
    assert(scene_id < InfraredSceneNum);
    return sm->states[scene_id];
}

void scene_manager_set_scene_state(SceneManager* sm, uint32_t scene_id, uint32_t state) {
    assert(scene_id < InfraredSceneNum);
    sm->states[scene_id] = state;
}

void scene_manager_next_scene(SceneManager* sm, uint32_t next_scene) {
    if(sm->depth > 0) {
        test_dispatch_on_exit(sm, sm->stack[sm->depth - 1]);
    }
    assert(sm->depth < 16);
    sm->stack[sm->depth++] = next_scene;
    test_dispatch_on_enter(sm, next_scene);
}

bool scene_manager_previous_scene(SceneManager* sm) {
    sm->prev_scene_calls++;
    if(sm->depth <= 1) return false;
    test_dispatch_on_exit(sm, sm->stack[sm->depth - 1]);
    sm->depth--;
    test_dispatch_on_enter(sm, sm->stack[sm->depth - 1]);
    return true;
}

bool scene_manager_has_previous_scene(const SceneManager* sm, uint32_t scene_id) {
    for(size_t i = 0; i + 1 < sm->depth; i++) {
        if(sm->stack[i] == scene_id) return true;
    }
    return false;
}

bool scene_manager_search_and_switch_to_previous_scene_one_of(
    SceneManager* sm,
    const uint32_t* scene_ids,
    size_t scene_ids_size) {
    if(sm->depth <= 1) return false;
    for(size_t i = sm->depth - 1; i > 0; i--) {
        uint32_t cand = sm->stack[i - 1];
        for(size_t j = 0; j < scene_ids_size; j++) {
            if(cand == scene_ids[j]) {
                test_dispatch_on_exit(sm, sm->stack[sm->depth - 1]);
                sm->depth = i;
                test_dispatch_on_enter(sm, cand);
                return true;
            }
        }
    }
    return false;
}

bool scene_manager_search_and_switch_to_previous_scene(SceneManager* sm, uint32_t scene_id) {
    return scene_manager_search_and_switch_to_previous_scene_one_of(sm, &scene_id, 1);
}

/* ---------------- Mock GUI Modules ---------------- */

struct ButtonPanel {
    View* view;
    size_t item_count;
};

struct ButtonMenu {
    View* view;
    size_t item_count;
    char header[64];
};

struct Submenu {
    size_t item_count;
    char header[64];
};

struct Popup {
    PopupCallback cb;
    void* ctx;
};

struct TextInput {
    char header[64];
    TextInputCallback cb;
    void* cb_ctx;
    char* text_buffer;
    size_t text_buffer_size;
    bool clear_default_text;
    TextInputValidatorCallback validator_cb;
    void* validator_ctx;
};

View* button_panel_get_view(ButtonPanel* bp) {
    return bp->view;
}
void button_panel_reset(ButtonPanel* bp) {
    bp->item_count = 0;
}
void button_panel_reserve(ButtonPanel* bp, size_t rx, size_t ry) {
    (void)bp;
    (void)rx;
    (void)ry;
}
void button_panel_add_item(
    ButtonPanel* bp,
    uint32_t index,
    uint16_t mx,
    uint16_t my,
    uint16_t x,
    uint16_t y,
    const Icon* icon,
    const Icon* icon_sel,
    ButtonItemCallback cb,
    void* ctx) {
    (void)index;
    (void)mx;
    (void)my;
    (void)x;
    (void)y;
    (void)icon;
    (void)icon_sel;
    (void)cb;
    (void)ctx;
    bp->item_count++;
}
void button_panel_add_icon(ButtonPanel* bp, uint16_t x, uint16_t y, const Icon* icon) {
    (void)bp;
    (void)x;
    (void)y;
    (void)icon;
}
void button_panel_add_label(ButtonPanel* bp, uint16_t x, uint16_t y, Font f, const char* s) {
    (void)bp;
    (void)x;
    (void)y;
    (void)f;
    (void)s;
}

View* button_menu_get_view(ButtonMenu* bm) {
    return bm->view;
}
void button_menu_reset(ButtonMenu* bm) {
    bm->item_count = 0;
    bm->header[0] = '\0';
}
void button_menu_set_header(ButtonMenu* bm, const char* header) {
    snprintf(bm->header, sizeof(bm->header), "%s", header);
}
ButtonMenuItem* button_menu_add_item(
    ButtonMenu* bm,
    const char* label,
    int32_t index,
    ButtonMenuItemCallback cb,
    ButtonMenuItemType type,
    void* ctx) {
    (void)label;
    (void)index;
    (void)cb;
    (void)type;
    (void)ctx;
    bm->item_count++;
    return NULL;
}

void submenu_set_header(Submenu* sm, const char* header) {
    snprintf(sm->header, sizeof(sm->header), "%s", header);
}
void submenu_add_item(
    Submenu* sm,
    const char* label,
    uint32_t index,
    SubmenuItemCallback cb,
    void* ctx) {
    (void)label;
    (void)index;
    (void)cb;
    (void)ctx;
    sm->item_count++;
}
void submenu_reset(Submenu* sm) {
    sm->item_count = 0;
}

void popup_set_icon(Popup* p, uint8_t x, uint8_t y, const Icon* icon) {
    (void)p;
    (void)x;
    (void)y;
    (void)icon;
}
void popup_set_header(Popup* p, const char* t, uint8_t x, uint8_t y, Align h, Align v) {
    (void)p;
    (void)t;
    (void)x;
    (void)y;
    (void)h;
    (void)v;
}
void popup_set_callback(Popup* p, PopupCallback cb) {
    p->cb = cb;
}
void popup_set_context(Popup* p, void* ctx) {
    p->ctx = ctx;
}
void popup_set_timeout(Popup* p, uint32_t ms) {
    (void)p;
    (void)ms;
}
void popup_enable_timeout(Popup* p) {
    (void)p;
}
void popup_reset(Popup* p) {
    memset(p, 0, sizeof(*p));
}

void text_input_reset(TextInput* ti) {
    memset(ti, 0, sizeof(*ti));
}
void text_input_set_header_text(TextInput* ti, const char* text) {
    snprintf(ti->header, sizeof(ti->header), "%s", text);
}
void text_input_set_result_callback(
    TextInput* ti,
    TextInputCallback cb,
    void* ctx,
    char* buf,
    size_t buf_size,
    bool clear_default) {
    ti->cb = cb;
    ti->cb_ctx = ctx;
    ti->text_buffer = buf;
    ti->text_buffer_size = buf_size;
    ti->clear_default_text = clear_default;
}
void text_input_set_validator(TextInput* ti, TextInputValidatorCallback cb, void* ctx) {
    ti->validator_cb = cb;
    ti->validator_ctx = ctx;
}
TextInputValidatorCallback text_input_get_validator_callback(TextInput* ti) {
    return ti->validator_cb;
}
void* text_input_get_validator_callback_context(TextInput* ti) {
    return ti->validator_ctx;
}

/* ---------------- Mock Storage / Dialogs / BruteForce / App Helpers ---------------- */

struct Storage {
    char existing_paths[16][128];
    size_t existing_count;
};

static Storage g_storage;

void* furi_record_open(const char* name) {
    assert(strcmp(name, RECORD_STORAGE) == 0);
    return &g_storage;
}

void furi_record_close(const char* name) {
    assert(strcmp(name, RECORD_STORAGE) == 0);
}

FS_Error storage_common_stat(Storage* storage, const char* path, FileInfo* fileinfo) {
    (void)fileinfo;
    for(size_t i = 0; i < storage->existing_count; i++) {
        if(strcmp(storage->existing_paths[i], path) == 0) {
            return FSE_OK;
        }
    }
    return FSE_NOT_EXIST;
}

bool storage_common_equivalent_path(Storage* storage, const char* p1, const char* p2) {
    (void)storage;
    return strcmp(p1, p2) == 0;
}

static void mock_storage_add_file(const char* path) {
    assert(g_storage.existing_count < 16);
    snprintf(g_storage.existing_paths[g_storage.existing_count++], 128, "%s", path);
}

static struct {
    size_t browser_show_calls;
    bool browser_return;
    char browser_selected[128];
    size_t blocking_task_starts;
    FuriThreadCallback last_task_cb;
    InfraredErrorCode last_task_result;
    size_t notification_calls;
    InfraredNotificationMessage last_notification;
    size_t error_dialog_calls;
    char last_error_msg[128];
    bool fail_next_create;
    char last_created_path[128];
    size_t created_count;
} g_env;

void dialog_file_browser_set_basic_options(
    DialogsFileBrowserOptions* opt,
    const char* ext,
    const Icon* icon) {
    memset(opt, 0, sizeof(*opt));
    opt->extension = ext;
    opt->icon = icon;
}

bool dialog_file_browser_show(
    DialogsApp* dialogs,
    FuriString* result_path,
    FuriString* path,
    const DialogsFileBrowserOptions* options) {
    (void)dialogs;
    (void)path;
    (void)options;
    g_env.browser_show_calls++;
    if(g_env.browser_return) {
        furi_string_set(result_path, g_env.browser_selected);
    }
    return g_env.browser_return;
}

FuriHalRtcLocaleUnits furi_hal_rtc_get_locale_units(void) {
    return FuriHalRtcLocaleUnitsMetric;
}

void dolphin_deed(DolphinDeed deed) {
    (void)deed;
}

struct InfraredBruteForce {
    const char* db_filename;
    bool is_started;
    uint32_t current_button_index;
    size_t button_count;
    char button_names[16][32];
    uint32_t record_counts[16];
    size_t calculate_calls;
    size_t add_record_calls;
    size_t start_calls;
    size_t stop_calls;
    size_t reset_calls;
    size_t send_calls;
    uint32_t last_sent_signal_index;
    size_t load_calls;
    bool fail_next_start;
};

void infrared_brute_force_set_db_filename(InfraredBruteForce* bf, const char* db_filename) {
    assert(!bf->is_started);
    bf->db_filename = db_filename;
}

void infrared_brute_force_add_record(InfraredBruteForce* bf, uint32_t index, const char* name) {
    bf->add_record_calls++;
    if(index >= bf->button_count) {
        bf->button_count = index + 1;
    }
    snprintf(bf->button_names[index], sizeof(bf->button_names[index]), "%s", name);
    /* Mirror real infrared_brute_force_add_record: overwrites record with empty signal array! */
    bf->record_counts[index] = 0;
}

InfraredErrorCode infrared_brute_force_calculate_messages_ex(
    InfraredBruteForce* bf,
    bool auto_detect_buttons,
    bool ignore_unknown_buttons) {
    (void)ignore_unknown_buttons;
    assert(!bf->is_started);
    bf->calculate_calls++;
    if(auto_detect_buttons) {
        bf->button_count = 3;
        snprintf(bf->button_names[0], 32, "Power");
        snprintf(bf->button_names[1], 32, "Vol_up");
        snprintf(bf->button_names[2], 32, "Mute");
    }
    for(size_t i = 0; i < bf->button_count; i++) {
        bf->record_counts[i] = 10;
    }
    return InfraredErrorCodeNone;
}

InfraredErrorCode infrared_brute_force_calculate_messages(InfraredBruteForce* bf) {
    return infrared_brute_force_calculate_messages_ex(bf, false, false);
}

bool infrared_brute_force_start(InfraredBruteForce* bf, uint32_t index, uint32_t* record_count) {
    assert(!bf->is_started);
    bf->start_calls++;
    if(bf->fail_next_start || index >= bf->button_count || bf->record_counts[index] == 0) {
        *record_count = 0;
        return false;
    }
    bf->is_started = true;
    bf->current_button_index = index;
    *record_count = bf->record_counts[index];
    return true;
}

bool infrared_brute_force_is_started(const InfraredBruteForce* bf) {
    return bf->is_started;
}

void infrared_brute_force_stop(InfraredBruteForce* bf) {
    assert(bf->is_started);
    bf->stop_calls++;
    bf->is_started = false;
}

bool infrared_brute_force_load_signal(
    InfraredBruteForce* bf,
    uint32_t signal_index,
    InfraredSignal* signal) {
    (void)signal;
    assert(bf->is_started);
    bf->load_calls++;
    return signal_index < bf->record_counts[bf->current_button_index];
}

const char* infrared_brute_force_get_current_record_name(const InfraredBruteForce* bf) {
    return bf->button_names[bf->current_button_index];
}

bool infrared_brute_force_send(InfraredBruteForce* bf, uint32_t signal_index) {
    assert(bf->is_started);
    if(signal_index >= bf->record_counts[bf->current_button_index]) return false;
    bf->send_calls++;
    bf->last_sent_signal_index = signal_index;
    return true;
}

void infrared_brute_force_reset(InfraredBruteForce* bf) {
    assert(!bf->is_started);
    bf->reset_calls++;
    bf->button_count = 0;
    memset(bf->record_counts, 0, sizeof(bf->record_counts));
}

size_t infrared_brute_force_get_button_count(const InfraredBruteForce* bf) {
    return bf->button_count;
}

const char* infrared_brute_force_get_button_name(const InfraredBruteForce* bf, size_t index) {
    if(index >= bf->button_count) return NULL;
    return bf->button_names[index];
}

void infrared_blocking_task_start(InfraredApp* infrared, FuriThreadCallback callback) {
    g_env.blocking_task_starts++;
    g_env.last_task_cb = callback;
    view_dispatcher_switch_to_view(infrared->view_dispatcher, InfraredViewLoading);
    g_env.last_task_result = callback(infrared);
}

InfraredErrorCode infrared_blocking_task_finalize(InfraredApp* infrared) {
    (void)infrared;
    return g_env.last_task_result;
}

void infrared_play_notification_message(
    const InfraredApp* infrared,
    InfraredNotificationMessage message) {
    (void)infrared;
    g_env.notification_calls++;
    g_env.last_notification = message;
}

void infrared_show_error_message(const InfraredApp* infrared, const char* fmt, ...) {
    (void)infrared;
    va_list args;
    va_start(args, fmt);
    vsnprintf(g_env.last_error_msg, sizeof(g_env.last_error_msg), fmt, args);
    va_end(args);
    g_env.error_dialog_calls++;
}

void infrared_text_store_set(InfraredApp* infrared, uint32_t bank, const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    vsnprintf(infrared->text_store[bank], INFRARED_TEXT_STORE_SIZE, fmt, args);
    va_end(args);
}

void infrared_text_input_callback(void* context) {
    InfraredApp* infrared = context;
    view_dispatcher_send_custom_event(
        infrared->view_dispatcher, InfraredCustomEventTypeTextEditDone);
}

void infrared_popup_closed_callback(void* context) {
    InfraredApp* infrared = context;
    view_dispatcher_send_custom_event(
        infrared->view_dispatcher, InfraredCustomEventTypePopupClosed);
}

InfraredErrorCode infrared_remote_create(InfraredRemote* remote, const char* path) {
    (void)remote;
    if(g_env.fail_next_create) {
        return InfraredErrorCodeFileOperationFailed;
    }
    snprintf(g_env.last_created_path, sizeof(g_env.last_created_path), "%s", path);
    g_env.created_count++;
    mock_storage_add_file(path);
    return InfraredErrorCodeNone;
}

InfraredErrorCode infrared_remote_load(InfraredRemote* remote, const char* path) {
    (void)remote;
    (void)path;
    return InfraredErrorCodeNone;
}

InfraredErrorCode infrared_remote_append_signal(
    InfraredRemote* remote,
    const InfraredSignal* signal,
    const char* name) {
    (void)remote;
    (void)signal;
    (void)name;
    return InfraredErrorCodeNone;
}

/* Replicate infrared_find_vacant_remote_name / infrared_add_named_remote_with_button /
 * infrared_add_remote_with_button directly matching applications/main/infrared/infrared_app.c */
void infrared_find_vacant_remote_name(FuriString* name, const char* path) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    FuriString* base_path = furi_string_alloc_set(path);
    furi_string_printf(
        base_path, "%s/%s%s", path, furi_string_get_cstr(name), INFRARED_APP_EXTENSION);
    FS_Error status = storage_common_stat(storage, furi_string_get_cstr(base_path), NULL);
    if(status == FSE_OK) {
        size_t dot = furi_string_search_rchar(base_path, '.');
        furi_string_left(base_path, dot);
        FuriString* path_temp = furi_string_alloc();
        uint32_t i = 1;
        do {
            furi_string_printf(
                path_temp,
                "%s%lu%s",
                furi_string_get_cstr(base_path),
                (unsigned long)++i,
                INFRARED_APP_EXTENSION);
            status = storage_common_stat(storage, furi_string_get_cstr(path_temp), NULL);
        } while(status == FSE_OK);
        furi_string_free(path_temp);
        if(status == FSE_NOT_EXIST) {
            furi_string_cat_printf(name, "%lu", (unsigned long)i);
        }
    }
    furi_string_free(base_path);
    furi_record_close(RECORD_STORAGE);
}

InfraredErrorCode infrared_add_named_remote_with_button(
    const InfraredApp* infrared,
    const char* remote_name,
    const char* button_name,
    const InfraredSignal* signal) {
    InfraredRemote* remote = infrared->remote;
    FuriString* new_path = furi_string_alloc_printf(
        "%s/%s%s", INFRARED_APP_FOLDER, remote_name, INFRARED_APP_EXTENSION);
    InfraredErrorCode error = InfraredErrorCodeNone;
    do {
        if(storage_common_stat(infrared->storage, furi_string_get_cstr(new_path), NULL) ==
           FSE_OK) {
            error = InfraredErrorCodeFileOperationFailed;
            break;
        }
        error = infrared_remote_create(remote, furi_string_get_cstr(new_path));
        if(INFRARED_ERROR_PRESENT(error)) break;
        error = infrared_remote_append_signal(remote, signal, button_name);
    } while(false);
    furi_string_free(new_path);
    return error;
}

InfraredErrorCode infrared_add_remote_with_button(
    const InfraredApp* infrared,
    const char* button_name,
    const InfraredSignal* signal) {
    FuriString* new_name = furi_string_alloc_set(INFRARED_DEFAULT_REMOTE_NAME);
    infrared_find_vacant_remote_name(new_name, INFRARED_APP_FOLDER);
    const InfraredErrorCode error = infrared_add_named_remote_with_button(
        infrared, furi_string_get_cstr(new_name), button_name, signal);
    furi_string_free(new_name);
    return error;
}

/* ---------------- Include Production Units Under Test ---------------- */

#include <applications/services/gui/modules/validators.c>

#include <applications/main/infrared/views/infrared_progress_view.c>
#include <applications/main/infrared/scenes/common/infrared_scene_universal_common.c>
#include <applications/main/infrared/scenes/infrared_scene_universal_from_file.c>
#include <applications/main/infrared/scenes/infrared_scene_universal_save.c>
#include <applications/main/infrared/scenes/infrared_scene_universal_save_name.c>
#include <applications/main/infrared/scenes/infrared_scene_universal_save_done.c>

static void test_dispatch_on_enter(SceneManager* sm, uint32_t scene_id) {
    void* ctx = sm->context;
    switch(scene_id) {
    case InfraredSceneUniversalRemote:
        infrared_scene_universal_remote_on_enter(ctx);
        break;
    case InfraredSceneUniversalFromFile:
        infrared_scene_universal_from_file_on_enter(ctx);
        break;
    case InfraredSceneUniversalSave:
        infrared_scene_universal_save_on_enter(ctx);
        break;
    case InfraredSceneUniversalSaveName:
        infrared_scene_universal_save_name_on_enter(ctx);
        break;
    case InfraredSceneUniversalSaveDone:
        infrared_scene_universal_save_done_on_enter(ctx);
        break;
    default:
        break;
    }
}

static void test_dispatch_on_exit(SceneManager* sm, uint32_t scene_id) {
    void* ctx = sm->context;
    switch(scene_id) {
    case InfraredSceneUniversalRemote:
        infrared_scene_universal_remote_on_exit(ctx);
        break;
    case InfraredSceneUniversalFromFile:
        infrared_scene_universal_from_file_on_exit(ctx);
        break;
    case InfraredSceneUniversalSave:
        infrared_scene_universal_save_on_exit(ctx);
        break;
    case InfraredSceneUniversalSaveName:
        infrared_scene_universal_save_name_on_exit(ctx);
        break;
    case InfraredSceneUniversalSaveDone:
        infrared_scene_universal_save_done_on_exit(ctx);
        break;
    default:
        break;
    }
}

/* ---------------- Test Harness ---------------- */

typedef struct {
    InfraredApp app;
    SceneManager sm;
    ViewDispatcher vd;
    ViewStack vs;
    View vs_view;
    ButtonPanel bp;
    View bp_view;
    ButtonMenu bm;
    View bm_view;
    Submenu submenu;
    Popup popup;
    TextInput text_input;
    InfraredBruteForce bf;
} TestFixture;

static void fixture_init(TestFixture* f) {
    memset(f, 0, sizeof(*f));
    memset(&g_storage, 0, sizeof(g_storage));
    memset(&g_env, 0, sizeof(g_env));
    memset(&g_canvas, 0, sizeof(g_canvas));

    f->vs.self_view = &f->vs_view;
    f->bp.view = &f->bp_view;
    f->bm.view = &f->bm_view;
    f->sm.context = &f->app;
    f->sm.stack[0] = InfraredSceneUniversal;
    f->sm.depth = 1;

    f->app.scene_manager = &f->sm;
    f->app.view_dispatcher = &f->vd;
    f->app.view_stack = &f->vs;
    f->app.button_panel = &f->bp;
    f->app.button_menu = &f->bm;
    f->app.submenu = &f->submenu;
    f->app.popup = &f->popup;
    f->app.text_input = &f->text_input;
    f->app.brute_force = &f->bf;
    f->app.storage = &g_storage;
    f->app.progress = infrared_progress_view_alloc();
    f->app.file_path = furi_string_alloc();
}

static void fixture_deinit(TestFixture* f) {
    infrared_progress_view_free(f->app.progress);
    furi_string_free(f->app.file_path);
}

/* ---------------- Test 1: Progress View Input & Draw Bounds ---------------- */

static InfraredProgressViewInput g_last_progress_input;
static size_t g_progress_input_calls;

static void progress_input_spy(void* ctx, InfraredProgressViewInput input) {
    (void)ctx;
    g_last_progress_input = input;
    g_progress_input_calls++;
}

static bool canvas_has_str(const char* text) {
    for(size_t i = 0; i < g_canvas.str_count; i++) {
        if(strcmp(g_canvas.strs[i].text, text) == 0) return true;
    }
    return false;
}

static void test_progress_view_controls_and_layout(void) {
    InfraredProgressView* pv = infrared_progress_view_alloc();
    infrared_progress_view_set_progress_total(pv, 10);
    infrared_progress_view_set_progress(pv, 4);
    infrared_progress_view_set_input_callback(pv, progress_input_spy, NULL);
    View* view = infrared_progress_view_get_view(pv);

    /* Sending state inputs */
    infrared_progress_view_set_paused(pv, false);
    g_progress_input_calls = 0;

    InputEvent ev = {.type = InputTypeShort, .key = InputKeyOk};
    assert(view->input_cb(&ev, view->context));
    assert(g_progress_input_calls == 1 && g_last_progress_input == InfraredProgressViewInputPause);

    ev.key = InputKeyBack;
    assert(view->input_cb(&ev, view->context));
    assert(g_progress_input_calls == 2 && g_last_progress_input == InfraredProgressViewInputStop);

    /* Paused state inputs: Back=Stop, OK=Resume, Up=SendSingle, Left/Right/Down */
    infrared_progress_view_set_paused(pv, true);

    ev.key = InputKeyBack;
    assert(view->input_cb(&ev, view->context));
    assert(g_last_progress_input == InfraredProgressViewInputStop);

    ev.key = InputKeyOk;
    assert(view->input_cb(&ev, view->context));
    assert(g_last_progress_input == InfraredProgressViewInputResume);

    ev.key = InputKeyUp;
    assert(view->input_cb(&ev, view->context));
    assert(g_last_progress_input == InfraredProgressViewInputSendSingle);

    ev.key = InputKeyLeft;
    assert(view->input_cb(&ev, view->context));
    assert(g_last_progress_input == InfraredProgressViewInputPreviousSignal);

    ev.key = InputKeyRight;
    assert(view->input_cb(&ev, view->context));
    assert(g_last_progress_input == InfraredProgressViewInputNextSignal);

    ev.key = InputKeyDown;
    assert(view->input_cb(&ev, view->context));
    assert(g_last_progress_input == InfraredProgressViewInputSave);

    /* Draw callback in paused state: verify labels and 63x81 frame bounds */
    memset(&g_canvas, 0, sizeof(g_canvas));
    Canvas dummy_canvas = {0};
    view->draw_cb(&dummy_canvas, view_get_model(view));

    assert(g_canvas.frame_x == 0 && g_canvas.frame_y == 25);
    assert(g_canvas.frame_w == 63 && g_canvas.frame_h == 81);
    assert(canvas_has_str("stop"));
    assert(canvas_has_str("resume"));
    assert(canvas_has_str("send 1"));
    assert(canvas_has_str("select"));
    assert(canvas_has_str("save"));

    /* Every icon and text baseline must sit inside the 63x81 frame interior */
    const int32_t inner_top = g_canvas.frame_y + 2;
    const int32_t inner_bottom = g_canvas.frame_y + (int32_t)g_canvas.frame_h - 2;
    const int32_t inner_left = g_canvas.frame_x + 2;
    const int32_t inner_right = g_canvas.frame_x + (int32_t)g_canvas.frame_w - 2;

    for(size_t i = 0; i < g_canvas.icon_count; i++) {
        DrawnIcon ic = g_canvas.icons[i];
        assert(ic.x >= inner_left);
        assert(ic.x + ic.icon->width <= inner_right);
        assert(ic.y >= inner_top);
        assert(ic.y + ic.icon->height <= inner_bottom);
    }
    for(size_t i = 0; i < g_canvas.str_count; i++) {
        DrawnStr st = g_canvas.strs[i];
        assert(st.x >= inner_left && st.x < inner_right);
        assert(st.y - 7 >= inner_top);
        assert(st.y <= inner_bottom);
    }

    infrared_progress_view_free(pv);
    printf("  [PASS] test_progress_view_controls_and_layout\n");
}

/* ---------------- Test 2: Built-in Universal Remote Pause/Back & Save/Return ---------------- */

static void test_builtin_universal_sweep_pause_and_save_return(void) {
    TestFixture f;
    fixture_init(&f);

    /* Select TVs (index 0) and enter InfraredSceneUniversalRemote */
    scene_manager_set_scene_state(&f.sm, InfraredSceneUniversal, 0);
    scene_manager_next_scene(&f.sm, InfraredSceneUniversalRemote);
    assert(g_env.blocking_task_starts == 1);
    assert(f.bf.calculate_calls == 1);
    size_t initial_add_record_calls = f.bf.add_record_calls;

    /* Complete background load task */
    SceneManagerEvent task_done = {
        .type = SceneManagerEventTypeCustom,
        .event = infrared_custom_event_pack(InfraredCustomEventTypeTaskFinished, 0),
    };
    assert(infrared_scene_universal_remote_on_event(&f.app, task_done));
    assert(f.vd.current_view == InfraredViewStack);

    /* Start sweeping button 2 (Vol_up) */
    SceneManagerEvent btn_ev = {
        .type = SceneManagerEventTypeCustom,
        .event = infrared_custom_event_pack(InfraredCustomEventTypeButtonSelected, 2),
    };
    assert(infrared_scene_universal_remote_on_event(&f.app, btn_ev));
    assert(f.bf.is_started);
    assert(view_stack_contains(&f.vs, infrared_progress_view_get_view(f.app.progress)));

    /* Send 4 signals via Tick (indices 0, 1, 2, 3 -> next index 4) */
    SceneManagerEvent tick = {.type = SceneManagerEventTypeTick};
    for(int i = 0; i < 4; i++) {
        assert(infrared_scene_universal_remote_on_event(&f.app, tick));
    }
    assert(f.bf.send_calls == 4);

    /* Pause -> signal_index becomes 3 */
    SceneManagerEvent pause_ev = {
        .type = SceneManagerEventTypeCustom,
        .event = infrared_custom_event_pack(
            InfraredCustomEventTypePopupInput, InfraredProgressViewInputPause),
    };
    assert(infrared_scene_universal_remote_on_event(&f.app, pause_ev));

    /* Step Right -> signal_index becomes 4 */
    SceneManagerEvent next_ev = {
        .type = SceneManagerEventTypeCustom,
        .event = infrared_custom_event_pack(
            InfraredCustomEventTypePopupInput, InfraredProgressViewInputNextSignal),
    };
    assert(infrared_scene_universal_remote_on_event(&f.app, next_ev));

    /* Send single (Up) -> sends index 4 once */
    SceneManagerEvent single_ev = {
        .type = SceneManagerEventTypeCustom,
        .event = infrared_custom_event_pack(
            InfraredCustomEventTypePopupInput, InfraredProgressViewInputSendSingle),
    };
    assert(infrared_scene_universal_remote_on_event(&f.app, single_ev));
    assert(f.bf.send_calls == 5);
    assert(f.bf.last_sent_signal_index == 4);

    /* Press Down (Save) -> closes brute_force handle, preserves dictionary on exit */
    SceneManagerEvent save_ev = {
        .type = SceneManagerEventTypeCustom,
        .event = infrared_custom_event_pack(
            InfraredCustomEventTypePopupInput, InfraredProgressViewInputSave),
    };
    assert(infrared_scene_universal_remote_on_event(&f.app, save_ev));
    assert(scene_manager_get_current_scene(&f.sm) == InfraredSceneUniversalSave);
    assert(!f.bf.is_started); /* File handle MUST be closed during Save */
    assert(f.bf.reset_calls == 0); /* Dictionary MUST be preserved */

    /* Press Back in Save -> returns to paused sweep without blocking SD reload */
    SceneManagerEvent back_ev = {.type = SceneManagerEventTypeBack};
    assert(infrared_scene_universal_save_on_event(&f.app, back_ev));
    assert(scene_manager_get_current_scene(&f.sm) == InfraredSceneUniversalRemote);
    assert(g_env.blocking_task_starts == 1); /* No reload spinner */
    assert(f.bf.calculate_calls == 1); /* No SD reload */
    assert(f.bf.add_record_calls == initial_add_record_calls); /* Records not overwritten */
    assert(f.bf.is_started);
    assert(f.bf.send_calls == 5); /* Zero accidental transmissions */
    assert(view_stack_contains(&f.vs, infrared_progress_view_get_view(f.app.progress)));

    InfraredProgressViewModel* model =
        view_get_model(infrared_progress_view_get_view(f.app.progress));
    assert(model->is_paused == true);
    assert(model->progress == 5); /* 0-based index 4 -> 1-based display 5/10 */
    assert(model->progress_total == 10);

    /* Tick while paused does nothing */
    assert(!infrared_scene_universal_remote_on_event(&f.app, tick));
    assert(f.bf.send_calls == 5);

    /* Press Back while paused -> Stop with zero transmissions */
    SceneManagerEvent stop_ev = {
        .type = SceneManagerEventTypeCustom,
        .event = infrared_custom_event_pack(
            InfraredCustomEventTypePopupInput, InfraredProgressViewInputStop),
    };
    assert(infrared_scene_universal_remote_on_event(&f.app, stop_ev));
    assert(!f.bf.is_started);
    assert(f.bf.send_calls == 5);
    assert(!view_stack_contains(&f.vs, infrared_progress_view_get_view(f.app.progress)));

    /* Press Back again -> exits UniversalRemote to parent and resets brute force */
    assert(infrared_scene_universal_remote_on_event(&f.app, back_ev));
    assert(scene_manager_get_current_scene(&f.sm) == InfraredSceneUniversal);
    assert(f.bf.reset_calls == 1);

    fixture_deinit(&f);
    printf("  [PASS] test_builtin_universal_sweep_pause_and_save_return\n");
}

/* ---------------- Test 3: Universal From File SaveDone & Return ---------------- */

static void test_universal_from_file_save_done_return(void) {
    TestFixture f;
    fixture_init(&f);

    g_env.browser_return = true;
    snprintf(g_env.browser_selected, sizeof(g_env.browser_selected), "/ext/infrared/custom.ir");

    scene_manager_next_scene(&f.sm, InfraredSceneUniversalFromFile);
    assert(g_env.browser_show_calls == 1);
    assert(g_env.blocking_task_starts == 1);
    assert(f.bf.calculate_calls == 1);

    SceneManagerEvent task_done = {
        .type = SceneManagerEventTypeCustom,
        .event = infrared_custom_event_pack(InfraredCustomEventTypeTaskFinished, 0),
    };
    assert(infrared_scene_universal_from_file_on_event(&f.app, task_done));
    assert(f.vd.current_view == InfraredViewStack);
    assert(f.bm.item_count == 3);

    /* Start button 1, send 2 signals, pause at index 1 */
    SceneManagerEvent btn_ev = {
        .type = SceneManagerEventTypeCustom,
        .event = infrared_custom_event_pack(InfraredCustomEventTypeButtonSelected, 1),
    };
    assert(infrared_scene_universal_from_file_on_event(&f.app, btn_ev));

    SceneManagerEvent tick = {.type = SceneManagerEventTypeTick};
    assert(infrared_scene_universal_from_file_on_event(&f.app, tick));
    assert(infrared_scene_universal_from_file_on_event(&f.app, tick));
    assert(f.bf.send_calls == 2);

    SceneManagerEvent pause_ev = {
        .type = SceneManagerEventTypeCustom,
        .event = infrared_custom_event_pack(
            InfraredCustomEventTypePopupInput, InfraredProgressViewInputPause),
    };
    assert(infrared_scene_universal_from_file_on_event(&f.app, pause_ev));

    /* Enter Save */
    SceneManagerEvent save_ev = {
        .type = SceneManagerEventTypeCustom,
        .event = infrared_custom_event_pack(
            InfraredCustomEventTypePopupInput, InfraredProgressViewInputSave),
    };
    assert(infrared_scene_universal_from_file_on_event(&f.app, save_ev));
    assert(scene_manager_get_current_scene(&f.sm) == InfraredSceneUniversalSave);
    assert(!f.bf.is_started);
    assert(f.bf.reset_calls == 0);

    /* Complete save through SaveDone */
    scene_manager_next_scene(&f.sm, InfraredSceneUniversalSaveDone);
    SceneManagerEvent popup_closed = {
        .type = SceneManagerEventTypeCustom,
        .event = InfraredCustomEventTypePopupClosed,
    };
    assert(infrared_scene_universal_save_done_on_event(&f.app, popup_closed));

    assert(scene_manager_get_current_scene(&f.sm) == InfraredSceneUniversalFromFile);
    assert(g_env.browser_show_calls == 1); /* File browser skipped */
    assert(g_env.blocking_task_starts == 1); /* No SD reload */
    assert(f.bf.calculate_calls == 1);
    assert(f.bm.item_count == 3); /* Repopulated from in-memory brute force */
    assert(f.bf.is_started);
    assert(f.bf.send_calls == 2); /* Zero extra transmissions */

    InfraredProgressViewModel* model =
        view_get_model(infrared_progress_view_get_view(f.app.progress));
    assert(model->is_paused == true);
    assert(model->progress == 2); /* index 1 -> display 2/10 */

    /* Stop and exit -> must reset brute force */
    SceneManagerEvent stop_ev = {
        .type = SceneManagerEventTypeCustom,
        .event = infrared_custom_event_pack(
            InfraredCustomEventTypePopupInput, InfraredProgressViewInputStop),
    };
    assert(infrared_scene_universal_from_file_on_event(&f.app, stop_ev));
    SceneManagerEvent back_ev = {.type = SceneManagerEventTypeBack};
    assert(infrared_scene_universal_from_file_on_event(&f.app, back_ev));
    assert(scene_manager_get_current_scene(&f.sm) == InfraredSceneUniversal);
    assert(f.bf.reset_calls == 1);

    fixture_deinit(&f);
    printf("  [PASS] test_universal_from_file_save_done_return\n");
}

/* ---------------- Test 4: SaveName Validator, Strict Create, Error Retention ---------------- */

static void test_save_name_validation_and_error_handling(void) {
    TestFixture f;
    fixture_init(&f);

    mock_storage_add_file("/ext/infrared/LivingRoom.ir");
    mock_storage_add_file("/ext/infrared/Remote.ir");

    infrared_text_store_set(&f.app, 1, "Power");
    scene_manager_next_scene(&f.sm, InfraredSceneUniversalSaveName);

    /* ValidatorIsFile must be attached */
    assert(f.text_input.validator_cb == validator_is_file_callback);
    assert(f.text_input.validator_ctx != NULL);

    /* Existing name fails inline validation */
    FuriString* err = furi_string_alloc();
    assert(!f.text_input.validator_cb("LivingRoom", err, f.text_input.validator_ctx));
    assert(!furi_string_empty(err));

    /* Fresh name passes inline validation */
    furi_string_reset(err);
    assert(f.text_input.validator_cb("Bedroom", err, f.text_input.validator_ctx));
    furi_string_free(err);

    /* Strict helper rejects duplicate without silent numeric suffixing */
    InfraredErrorCode dup_err =
        infrared_add_named_remote_with_button(&f.app, "LivingRoom", "Power", f.app.current_signal);
    assert(INFRARED_ERROR_PRESENT(dup_err));
    assert(g_env.created_count == 0);

    /* Standard learn helper still auto-selects vacant name (Remote2) */
    InfraredErrorCode learn_err =
        infrared_add_remote_with_button(&f.app, "Power", f.app.current_signal);
    assert(!INFRARED_ERROR_PRESENT(learn_err));
    assert(strcmp(g_env.last_created_path, "/ext/infrared/Remote2.ir") == 0);

    /* Simulated file creation failure in SaveName shows error and keeps user in TextInput */
    infrared_text_store_set(&f.app, 0, "Bedroom");
    g_env.fail_next_create = true;
    size_t prev_calls_before = f.sm.prev_scene_calls;

    SceneManagerEvent done_ev = {
        .type = SceneManagerEventTypeCustom,
        .event = InfraredCustomEventTypeTextEditDone,
    };
    assert(infrared_scene_universal_save_name_on_event(&f.app, done_ev));
    assert(g_env.error_dialog_calls == 1);
    assert(strcmp(g_env.last_error_msg, "Failed to\ncreate file") == 0);
    assert(scene_manager_get_current_scene(&f.sm) == InfraredSceneUniversalSaveName);
    assert(f.sm.prev_scene_calls == prev_calls_before);
    assert(strcmp(f.app.text_store[0], "Bedroom") == 0); /* Typed name intact */

    /* Retrying after storage recovers succeeds and moves to SaveDone (and frees validator on exit) */
    g_env.fail_next_create = false;
    assert(infrared_scene_universal_save_name_on_event(&f.app, done_ev));
    assert(scene_manager_get_current_scene(&f.sm) == InfraredSceneUniversalSaveDone);
    assert(strcmp(g_env.last_created_path, "/ext/infrared/Bedroom.ir") == 0);

    fixture_deinit(&f);
    printf("  [PASS] test_save_name_validation_and_error_handling\n");
}

int main(void) {
    test_progress_view_controls_and_layout();
    test_builtin_universal_sweep_pause_and_save_return();
    test_universal_from_file_save_done_return();
    test_save_name_validation_and_error_handling();
    printf("infrared_universal_sweep host tests passed!\n");
    return 0;
}
