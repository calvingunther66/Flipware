#define _POSIX_C_SOURCE 200809L

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <furi.h>
#include <gui/canvas_i.h>
#include <gui/elements.h>
#include <gui/icon_animation_i.h>
#include <gui/view.h>
#include <flipper_application/plugins/plugin_manager.h>
#include <gui/modules/button_menu.h>
#include <gui/modules/variable_item_list.h>
#include <gui/modules/file_browser.h>
#include <gui/modules/file_browser_worker.h>
#include <gui/modules/menu.h>
#include <gui/modules/menu_style_plugin.h>
#include <momentum/asset_packs_i.h>
#include <momentum/settings.h>
#include <assets_icons.h>

#include "applications/main/archive/archive_i.h"
#include "applications/main/archive/views/archive_browser_view.h"
#include "applications/main/archive/helpers/archive_browser.h"

/* ---------------- Global settings & icons ---------------- */

MomentumSettings momentum_settings = {
    .scroll_marquee = false,
    .dark_mode = false,
    .popup_overlay = false,
    .sort_dirs_first = true,
    .menu_style = MenuStyleList,
    .browser_path_mode = BrowserPathFull,
};
AssetPacks* asset_packs = NULL;
const ElfApiInterface* firmware_api_interface = NULL;

#define DEFINE_ICON(name, w, h) const Icon name = {.width = (w), .height = (h)}
DEFINE_ICON(I_Lock_7x8, 7, 8);
DEFINE_ICON(I_WarningDolphin_45x42, 45, 42);
DEFINE_ICON(I_loading_10px, 10, 10);
DEFINE_ICON(I_back_10px, 10, 10);
DEFINE_ICON(I_dir_10px, 10, 10);
DEFINE_ICON(I_unknown_10px, 10, 10);
DEFINE_ICON(A_Loading_24, 24, 24);
DEFINE_ICON(A_Plugins_14, 14, 14);
DEFINE_ICON(I_ibutt_10px, 10, 10);
DEFINE_ICON(I_Nfc_10px, 10, 10);
DEFINE_ICON(I_sub1_10px, 10, 10);
DEFINE_ICON(I_125_10px, 10, 10);
DEFINE_ICON(I_ir_10px, 10, 10);
DEFINE_ICON(I_subplaylist_10px, 10, 10);
DEFINE_ICON(I_subrem_10px, 10, 10);
DEFINE_ICON(I_ir_scope_10px, 10, 10);
DEFINE_ICON(I_badusb_10px, 10, 10);
DEFINE_ICON(I_music_10px, 10, 10);
DEFINE_ICON(I_mag_card_10px, 10, 10);
DEFINE_ICON(I_xremote_10px, 10, 10);
DEFINE_ICON(I_u2f_10px, 10, 10);
DEFINE_ICON(I_settings_10px, 10, 10);
DEFINE_ICON(I_Apps_10px, 10, 10);
DEFINE_ICON(I_js_script_10px, 10, 10);
DEFINE_ICON(I_search_10px, 10, 10);
DEFINE_ICON(I_update_10px, 10, 10);
DEFINE_ICON(I_floppydisk_10px, 10, 10);
DEFINE_ICON(I_protopirate_10px, 10, 10);
DEFINE_ICON(I_Background_128x11, 128, 11);
DEFINE_ICON(I_ButtonCenter_7x7, 7, 7);
DEFINE_ICON(I_ButtonLeft_4x7, 4, 7);
DEFINE_ICON(I_ButtonRight_4x7, 4, 7);
DEFINE_ICON(I_ButtonUp_7x4, 7, 4);
DEFINE_ICON(I_ButtonDown_7x4, 7, 4);
DEFINE_ICON(I_InfraredArrowUp_4x8, 4, 8);
DEFINE_ICON(I_InfraredArrowDown_4x8, 4, 8);

/* ---------------- Instrumented draw capture & GUI counters ---------------- */

static Canvas g_canvas;
static bool g_in_draw_callback = false;
static uint32_t g_gui_redraw_count = 0;
static uint32_t g_canvas_commit_count = 0;

typedef struct {
    char text[256];
    int32_t x;
    int32_t y;
    bool aligned;
} DrawnText;

#define MAX_DRAWN_TEXTS 64
static DrawnText g_drawn_texts[MAX_DRAWN_TEXTS];
static size_t g_drawn_text_count = 0;

static void reset_drawn_texts(void) {
    g_drawn_text_count = 0;
}

static void record_drawn_text(int32_t x, int32_t y, const char* str, bool aligned) {
    if(g_drawn_text_count < MAX_DRAWN_TEXTS) {
        DrawnText* d = &g_drawn_texts[g_drawn_text_count++];
        d->x = x;
        d->y = y;
        d->aligned = aligned;
        snprintf(d->text, sizeof(d->text), "%s", str ? str : "");
    }
}

void __wrap_canvas_draw_str(Canvas* canvas, int32_t x, int32_t y, const char* str) {
    (void)canvas;
    record_drawn_text(x, y, str, false);
}

void __wrap_canvas_draw_str_aligned(
    Canvas* canvas,
    int32_t x,
    int32_t y,
    Align horizontal,
    Align vertical,
    const char* str) {
    (void)canvas;
    (void)horizontal;
    (void)vertical;
    record_drawn_text(x, y, str, true);
}

/* u8g2 / canvas hardware stubs */
void u8g2_ClearBuffer(u8g2_t* u8g2) {
    (void)u8g2;
}
void u8g2_FillBuffer(u8g2_t* u8g2) {
    (void)u8g2;
}
void u8g2_SendBuffer(u8g2_t* u8g2) {
    (void)u8g2;
    g_canvas_commit_count++;
}
void u8g2_SetDrawColor(u8g2_t* u8g2, uint8_t color_index) {
    (void)u8g2;
    (void)color_index;
}
void u8g2_DrawBox(u8g2_t* u8g2, u8g2_uint_t x, u8g2_uint_t y, u8g2_uint_t w, u8g2_uint_t h) {
    (void)u8g2;
    (void)x;
    (void)y;
    (void)w;
    (void)h;
}
void u8g2_DrawRBox(
    u8g2_t* u8g2,
    u8g2_uint_t x,
    u8g2_uint_t y,
    u8g2_uint_t w,
    u8g2_uint_t h,
    u8g2_uint_t r) {
    (void)u8g2;
    (void)x;
    (void)y;
    (void)w;
    (void)h;
    (void)r;
}
void u8g2_DrawFrame(u8g2_t* u8g2, u8g2_uint_t x, u8g2_uint_t y, u8g2_uint_t w, u8g2_uint_t h) {
    (void)u8g2;
    (void)x;
    (void)y;
    (void)w;
    (void)h;
}
void u8g2_DrawRFrame(
    u8g2_t* u8g2,
    u8g2_uint_t x,
    u8g2_uint_t y,
    u8g2_uint_t w,
    u8g2_uint_t h,
    u8g2_uint_t r) {
    (void)u8g2;
    (void)x;
    (void)y;
    (void)w;
    (void)h;
    (void)r;
}
void u8g2_DrawPixel(u8g2_t* u8g2, u8g2_uint_t x, u8g2_uint_t y) {
    (void)u8g2;
    (void)x;
    (void)y;
}
void u8g2_DrawLine(u8g2_t* u8g2, u8g2_uint_t x0, u8g2_uint_t y0, u8g2_uint_t x1, u8g2_uint_t y1) {
    (void)u8g2;
    (void)x0;
    (void)y0;
    (void)x1;
    (void)y1;
}
void u8g2_DrawHLine(u8g2_t* u8g2, u8g2_uint_t x, u8g2_uint_t y, u8g2_uint_t w) {
    (void)u8g2;
    (void)x;
    (void)y;
    (void)w;
}
void u8g2_DrawVLine(u8g2_t* u8g2, u8g2_uint_t x, u8g2_uint_t y, u8g2_uint_t h) {
    (void)u8g2;
    (void)x;
    (void)y;
    (void)h;
}
void u8g2_DrawXBMP(
    u8g2_t* u8g2,
    u8g2_uint_t x,
    u8g2_uint_t y,
    u8g2_uint_t w,
    u8g2_uint_t h,
    const uint8_t* bitmap) {
    (void)u8g2;
    (void)x;
    (void)y;
    (void)w;
    (void)h;
    (void)bitmap;
}
void u8g2_SetDisplayRotation(u8g2_t* u8g2, const u8g2_cb_t* u8g2_cb) {
    (void)u8g2;
    (void)u8g2_cb;
}
void u8g2_SetBitmapMode(u8g2_t* u8g2, uint8_t is_transparent) {
    (void)u8g2;
    (void)is_transparent;
}
void compress_icon_decode(CompressIcon* instance, const uint8_t* icon_data, uint8_t** decoded_buff) {
    (void)instance;
    (void)icon_data;
    static uint8_t dummy[16];
    *decoded_buff = dummy;
}
const u8g2_cb_t u8g2_cb_r0 = {0};
const u8g2_cb_t u8g2_cb_r1 = {0};
const u8g2_cb_t u8g2_cb_r2 = {0};
const u8g2_cb_t u8g2_cb_r3 = {0};
void __wrap_canvas_draw_icon(Canvas* canvas, int32_t x, int32_t y, const Icon* icon) {
    (void)canvas;
    (void)x;
    (void)y;
    (void)icon;
}
void __wrap_canvas_draw_icon_animation(
    Canvas* canvas,
    int32_t x,
    int32_t y,
    IconAnimation* icon_animation) {
    (void)canvas;
    (void)x;
    (void)y;
    (void)icon_animation;
}
void __wrap_canvas_draw_icon_animation_ex(
    Canvas* canvas,
    int32_t x,
    int32_t y,
    size_t width_scale,
    size_t height_scale,
    IconAnimation* icon_animation) {
    (void)canvas;
    (void)x;
    (void)y;
    (void)width_scale;
    (void)height_scale;
    (void)icon_animation;
}
void __wrap_canvas_draw_bitmap(
    Canvas* canvas,
    int32_t x,
    int32_t y,
    size_t width,
    size_t height,
    const uint8_t* compressed_bitmap_data) {
    (void)canvas;
    (void)x;
    (void)y;
    (void)width;
    (void)height;
    (void)compressed_bitmap_data;
}
void __wrap_canvas_draw_overlay(Canvas* canvas) {
    (void)canvas;
}

static void init_test_canvas(Canvas* canvas) {
    memset(canvas, 0, sizeof(*canvas));
    canvas->fb.u8x8.utf8_state = 0;
    canvas->fb.font_decode.dir = 0;
    canvas->width = 128;
    canvas->height = 64;
    canvas->orientation = CanvasOrientationHorizontal;
    canvas->mutex = furi_mutex_alloc(FuriMutexTypeNormal);
    CanvasCallbackPairArray_init(canvas->canvas_callback_pair);
    canvas_reset(canvas);
}

/* ---------------- Instrumented FuriMutex / FuriTimer / FuriThread ---------------- */

struct FuriMutex {
    int dummy;
};

FuriMutex* furi_mutex_alloc(FuriMutexType type) {
    (void)type;
    return calloc(1, sizeof(FuriMutex));
}
void furi_mutex_free(FuriMutex* instance) {
    free(instance);
}
FuriStatus furi_mutex_acquire(FuriMutex* instance, uint32_t timeout) {
    (void)instance;
    (void)timeout;
    return FuriStatusOk;
}
FuriStatus furi_mutex_release(FuriMutex* instance) {
    (void)instance;
    return FuriStatusOk;
}

struct FuriTimer {
    FuriTimerCallback cb;
    FuriTimerType type;
    void* context;
    bool armed;
    uint32_t ticks;
    uint32_t start_count;
    uint32_t stop_count;
    uint32_t fire_count;
};

#define MAX_TIMERS 16
static FuriTimer* g_timers[MAX_TIMERS];
static size_t g_timer_count = 0;

FuriTimer* furi_timer_alloc(FuriTimerCallback func, FuriTimerType type, void* context) {
    FuriTimer* t = calloc(1, sizeof(FuriTimer));
    t->cb = func;
    t->type = type;
    t->context = context;
    assert(g_timer_count < MAX_TIMERS);
    g_timers[g_timer_count++] = t;
    return t;
}

void furi_timer_free(FuriTimer* instance) {
    for(size_t i = 0; i < g_timer_count; i++) {
        if(g_timers[i] == instance) {
            g_timers[i] = g_timers[--g_timer_count];
            break;
        }
    }
    free(instance);
}

FuriStatus furi_timer_start(FuriTimer* instance, uint32_t ticks) {
    assert(instance);
    /* Guardrail: NEVER call FreeRTOS timer APIs from inside draw_callback */
    assert(!g_in_draw_callback);
    instance->armed = true;
    instance->ticks = ticks;
    instance->start_count++;
    return FuriStatusOk;
}

FuriStatus furi_timer_stop(FuriTimer* instance) {
    assert(instance);
    /* Guardrail: NEVER call FreeRTOS timer APIs from inside draw_callback */
    assert(!g_in_draw_callback);
    instance->armed = false;
    instance->stop_count++;
    return FuriStatusOk;
}

static bool test_timer_fire(FuriTimer* t) {
    assert(t);
    if(!t->armed) return false;
    if(t->type == FuriTimerTypeOnce) {
        t->armed = false;
    }
    t->fire_count++;
    t->cb(t->context);
    return true;
}

struct FuriThread {
    FuriThreadCallback cb;
    void* context;
    bool stop_requested;
};

static FuriThread* g_last_thread = NULL;

FuriThread* furi_thread_alloc_ex(
    const char* name,
    uint32_t stack_size,
    FuriThreadCallback callback,
    void* context) {
    (void)name;
    (void)stack_size;
    FuriThread* t = calloc(1, sizeof(FuriThread));
    t->cb = callback;
    t->context = context;
    g_last_thread = t;
    return t;
}
void furi_thread_start(FuriThread* thread) {
    (void)thread;
}
void furi_thread_join(FuriThread* thread) {
    (void)thread;
}
void furi_thread_free(FuriThread* thread) {
    if(g_last_thread == thread) g_last_thread = NULL;
    free(thread);
}
FuriThreadId furi_thread_get_id(FuriThread* thread) {
    return thread;
}
uint32_t furi_thread_flags_set(FuriThreadId thread_id, uint32_t flags) {
    (void)thread_id;
    (void)flags;
    return 0;
}
uint32_t furi_thread_flags_wait(uint32_t flags, uint32_t options, uint32_t timeout) {
    (void)flags;
    (void)options;
    (void)timeout;
    return (1U << 1); /* MenuStyleWorkerFlagStop so worker exits after 1 iteration */
}
uint32_t furi_kernel_get_tick_frequency(void) {
    return 1000;
}
void* furi_record_open(const char* name) {
    (void)name;
    return NULL;
}
void furi_record_close(const char* name) {
    (void)name;
}

/* IconAnimation stubs */
IconAnimation* icon_animation_alloc(const Icon* icon) {
    IconAnimation* a = calloc(1, sizeof(IconAnimation));
    a->icon = icon;
    return a;
}
void icon_animation_free(IconAnimation* instance) {
    free(instance);
}
void icon_animation_start(IconAnimation* instance) {
    if(instance) instance->running = true;
}
void icon_animation_stop(IconAnimation* instance) {
    if(instance) instance->running = false;
}

/* PluginManager stubs */
static const MenuStylePlugin* g_mock_plugin = NULL;

struct PluginManager {
    const MenuStylePlugin* ep;
};

PluginManager* plugin_manager_alloc(
    const char* application_id,
    uint32_t api_version,
    const ElfApiInterface* api_interface) {
    (void)application_id;
    (void)api_version;
    (void)api_interface;
    return calloc(1, sizeof(PluginManager));
}
void plugin_manager_free(PluginManager* manager) {
    free(manager);
}
PluginManagerError plugin_manager_load_single(PluginManager* manager, const char* path) {
    (void)path;
    if(g_mock_plugin) {
        manager->ep = g_mock_plugin;
        return PluginManagerErrorNone;
    }
    return PluginManagerErrorLoaderError;
}
uint32_t plugin_manager_get_count(PluginManager* manager) {
    return (manager && manager->ep) ? 1 : 0;
}
const void* plugin_manager_get_ep(PluginManager* manager, uint32_t index) {
    (void)index;
    return manager ? manager->ep : NULL;
}

/* ---------------- Instrumented View + GUI redraw simulation ---------------- */

static View* g_active_view = NULL;

static void simulate_gui_redraw(View* view) {
    if(!view || view != g_active_view || !view->draw_callback) return;
    g_gui_redraw_count++;
    canvas_reset(&g_canvas);
    reset_drawn_texts();
    g_in_draw_callback = true;
    view->draw_callback(&g_canvas, view->model);
    g_in_draw_callback = false;
    canvas_commit(&g_canvas);
}

View* view_alloc(void) {
    return calloc(1, sizeof(View));
}
void view_free(View* view) {
    if(!view) return;
    if(g_active_view == view) g_active_view = NULL;
    free(view->model);
    free(view);
}
void view_set_context(View* view, void* context) {
    view->context = context;
}
void view_set_orientation(View* view, ViewOrientation orientation) {
    view->orientation = orientation;
}
void view_allocate_model(View* view, ViewModelType type, size_t size) {
    (void)type;
    view->model = calloc(1, size);
}
void view_set_draw_callback(View* view, ViewDrawCallback callback) {
    view->draw_callback = callback;
}
void view_set_input_callback(View* view, ViewInputCallback callback) {
    view->input_callback = callback;
}
void view_set_enter_callback(View* view, ViewCallback callback) {
    view->enter_callback = callback;
}
void view_set_exit_callback(View* view, ViewCallback callback) {
    view->exit_callback = callback;
}
void view_tie_icon_animation(View* view, IconAnimation* icon_animation) {
    (void)view;
    (void)icon_animation;
}
void* view_get_model(View* view) {
    return view->model;
}
void view_commit_model(View* view, bool update) {
    if(update) {
        simulate_gui_redraw(view);
    }
}

static void test_view_enter(View* view) {
    g_active_view = view;
    if(view->enter_callback) {
        view->enter_callback(view->context);
    } else {
        simulate_gui_redraw(view);
    }
}

static void test_view_exit(View* view) {
    if(view->exit_callback) {
        view->exit_callback(view->context);
    }
    if(g_active_view == view) g_active_view = NULL;
}

static void test_view_input(View* view, InputKey key, InputType type) {
    InputEvent ev = {.key = key, .type = type};
    if(view->input_callback) {
        view->input_callback(&ev, view->context);
    }
}

/* ---------------- FileBrowserWorker & Path & Archive stubs ---------------- */

struct BrowserWorker {
    void* context;
    BrowserWorkerFolderOpenCallback folder_cb;
    BrowserWorkerListLoadCallback list_cb;
    BrowserWorkerListItemCallback item_cb;
    BrowserWorkerLongLoadCallback long_load_cb;
    FuriString* path;
};

static BrowserWorker* g_last_worker = NULL;

BrowserWorker* file_browser_worker_alloc(
    FuriString* path,
    const char* base_path,
    const char* ext_filter,
    bool skip_assets,
    bool hide_dot_files) {
    (void)base_path;
    (void)ext_filter;
    (void)skip_assets;
    (void)hide_dot_files;
    BrowserWorker* w = calloc(1, sizeof(BrowserWorker));
    w->path = furi_string_alloc_set(path);
    g_last_worker = w;
    return w;
}
void file_browser_worker_free(BrowserWorker* browser) {
    if(!browser) return;
    furi_string_free(browser->path);
    free(browser);
    g_last_worker = NULL;
}
void file_browser_worker_set_callback_context(BrowserWorker* browser, void* context) {
    browser->context = context;
}
void file_browser_worker_set_folder_callback(
    BrowserWorker* browser,
    BrowserWorkerFolderOpenCallback cb) {
    browser->folder_cb = cb;
}
void file_browser_worker_set_list_callback(
    BrowserWorker* browser,
    BrowserWorkerListLoadCallback cb) {
    browser->list_cb = cb;
}
void file_browser_worker_set_item_callback(
    BrowserWorker* browser,
    BrowserWorkerListItemCallback cb) {
    browser->item_cb = cb;
}
void file_browser_worker_set_long_load_callback(
    BrowserWorker* browser,
    BrowserWorkerLongLoadCallback cb) {
    browser->long_load_cb = cb;
}
void file_browser_worker_load(BrowserWorker* browser, uint32_t offset, uint32_t count) {
    (void)browser;
    (void)offset;
    (void)count;
}
void file_browser_worker_folder_enter(BrowserWorker* browser, FuriString* path, int32_t item_idx) {
    (void)browser;
    (void)path;
    (void)item_idx;
}
void file_browser_worker_folder_exit(BrowserWorker* browser) {
    (void)browser;
}
bool file_browser_worker_is_in_start_folder(BrowserWorker* browser) {
    (void)browser;
    return true;
}
const FuriString* file_browser_worker_get_path_current(BrowserWorker* browser) {
    return browser->path;
}

void path_extract_filename(FuriString* path, FuriString* filename, bool trim_ext) {
    (void)trim_ext;
    const char* s = furi_string_get_cstr(path);
    const char* slash = strrchr(s, '/');
    furi_string_set_str(filename, slash ? slash + 1 : s);
}
void path_extract_basename(const char* path, FuriString* basename) {
    const char* slash = strrchr(path, '/');
    furi_string_set_str(basename, slash ? slash + 1 : path);
}
void path_concat(const char* path_first, const char* path_second, FuriString* out_path) {
    furi_string_printf(out_path, "%s/%s", path_first, path_second);
}

/* Archive helper stubs required by archive_browser_view.c */
bool archive_is_home(ArchiveBrowserView* browser) {
    return browser->is_root;
}
bool archive_is_item_in_array(ArchiveBrowserViewModel* model, uint32_t idx) {
    size_t array_size = files_array_size(model->files);
    return (idx < (uint32_t)model->array_offset + array_size) &&
           (idx >= (uint32_t)model->array_offset);
}
bool archive_is_file_list_load_required(ArchiveBrowserViewModel* model) {
    (void)model;
    return false;
}
ArchiveFile_t* archive_get_current_file(ArchiveBrowserView* browser) {
    (void)browser;
    return NULL;
}
void archive_update_offset(ArchiveBrowserView* browser) {
    with_view_model(
        browser->view,
        ArchiveBrowserViewModel * model,
        {
            uint16_t bounds = model->item_cnt > 3 ? 2 : model->item_cnt;
            if((model->item_cnt > 3u) && (model->item_idx >= ((int32_t)model->item_cnt - 1))) {
                model->list_offset = model->item_idx - 3;
            } else if(model->list_offset < model->item_idx - bounds) {
                model->list_offset =
                    CLAMP(model->item_idx - 2, (int32_t)model->item_cnt - bounds, 0);
            } else if(model->list_offset > model->item_idx - bounds) {
                model->list_offset =
                    CLAMP(model->item_idx - 1, (int32_t)model->item_cnt - bounds, 0);
            }
        },
        true);
}
void archive_switch_tab(ArchiveBrowserView* browser, InputKey key) {
    (void)browser;
    (void)key;
}
uint32_t scene_manager_get_scene_state(const SceneManager* scene_manager, uint32_t scene_id) {
    (void)scene_manager;
    (void)scene_id;
    return 0;
}

/* ---------------- Helper to find the last allocated timer ---------------- */

static FuriTimer* find_last_timer(void) {
    assert(g_timer_count > 0);
    return g_timers[g_timer_count - 1];
}

/* ---------------- Test 1: VariableItemList ---------------- */

static void vil_change_cb(VariableItem* item) {
    uint8_t idx = variable_item_get_current_value_index(item);
    if(idx == 0) {
        variable_item_set_current_value_text(item, "Off");
    } else {
        variable_item_set_current_value_text(item, "VeryLongValueTextThatOverflows");
    }
}

static void test_variable_item_list(void) {
    g_gui_redraw_count = 0;
    g_canvas_commit_count = 0;

    VariableItemList* list = variable_item_list_alloc();
    View* view = variable_item_list_get_view(list);
    FuriTimer* scroll_timer = find_last_timer();

    /* Requirement 3 & 4: one-shot timer, NOT started at alloc */
    assert(scroll_timer->type == FuriTimerTypeOnce);
    assert(!scroll_timer->armed);
    assert(scroll_timer->start_count == 0);

    VariableItem* item0 = variable_item_list_add(list, "Short", 2, vil_change_cb, NULL);
    variable_item_set_current_value_text(item0, "Off");
    VariableItem* item1 =
        variable_item_list_add(list, "VeryLongLabelThatDefinitelyOverflowsColumn", 1, NULL, NULL);
    variable_item_set_current_value_text(item1, "On");

    /* set_selected_item while view is inactive must NOT arm timer */
    variable_item_list_set_selected_item(list, 1);
    assert(!scroll_timer->armed);
    variable_item_list_set_selected_item(list, 0);
    assert(!scroll_timer->armed);

    /* Enter view on fitting item0 */
    g_gui_redraw_count = 0;
    g_canvas_commit_count = 0;
    test_view_enter(view);
    assert(g_gui_redraw_count == 1);
    assert(g_canvas_commit_count == 1);
    assert(scroll_timer->armed && scroll_timer->ticks == 333);

    /* First one-shot tick fires: scroll_needed is false -> 0 redraws, timer disarms */
    assert(test_timer_fire(scroll_timer));
    assert(g_gui_redraw_count == 1);
    assert(g_canvas_commit_count == 1);
    assert(!scroll_timer->armed);

    /* Idle: 0 further ticks */
    assert(!test_timer_fire(scroll_timer));

    /* Change item0 value to overflowing text via Right key -> arms timer and scrolls! */
    test_view_input(view, InputKeyRight, InputTypeShort);
    assert(scroll_timer->armed && scroll_timer->ticks == 333);
    uint32_t redraws_before = g_gui_redraw_count;

    /* Tick 1 (initial delay = 1 tick) -> redraws and re-arms */
    assert(test_timer_fire(scroll_timer));
    assert(g_gui_redraw_count == redraws_before + 1);
    assert(scroll_timer->armed && scroll_timer->ticks == 333);

    /* Tick 2 -> advances scroll by 1 char */
    assert(test_timer_fire(scroll_timer));
    assert(g_gui_redraw_count == redraws_before + 2);
    assert(scroll_timer->armed);

    /* Change item0 value back to short "Off" via Left key -> disarms after check tick */
    test_view_input(view, InputKeyLeft, InputTypeShort);
    assert(scroll_timer->armed);
    redraws_before = g_gui_redraw_count;
    assert(test_timer_fire(scroll_timer));
    assert(g_gui_redraw_count == redraws_before); /* 0 redraws */
    assert(!scroll_timer->armed);

    /* Navigate down to overflowing label item1 -> scrolls in both standard and marquee modes */
    for(int m = 0; m < 2; m++) {
        momentum_settings.scroll_marquee = (m != 0);
        variable_item_list_set_selected_item(list, 1);
        assert(scroll_timer->armed && scroll_timer->ticks == 333);
        char frame0[256];
        /* item0: [0]=label, [1]=value, [2]=">"; item1: [3]=label */
        snprintf(frame0, sizeof(frame0), "%s", g_drawn_texts[3].text);

        /* Tick 1 (scroll_counter=1 -> effective 0, initial delay) */
        assert(test_timer_fire(scroll_timer));
        assert(scroll_timer->armed);
        assert(strcmp(frame0, g_drawn_texts[3].text) == 0);

        /* Tick 2 (scroll_counter=2 -> effective 1, text shifted!) */
        assert(test_timer_fire(scroll_timer));
        assert(scroll_timer->armed);
        assert(strcmp(frame0, g_drawn_texts[3].text) != 0);
    }
    momentum_settings.scroll_marquee = false;

    /* Exit view -> immediately stops timer, 0 callbacks while exited */
    uint32_t fires_at_exit = scroll_timer->fire_count;
    test_view_exit(view);
    assert(!scroll_timer->armed);
    assert(!test_timer_fire(scroll_timer));
    assert(scroll_timer->fire_count == fires_at_exit);

    /* set_selected_item after exit must not re-arm */
    variable_item_list_set_selected_item(list, 1);
    assert(!scroll_timer->armed);

    variable_item_list_free(list);
    printf("PASS test_variable_item_list\n");
}

/* ---------------- Test 2: FileBrowser ---------------- */

static void test_file_browser(void) {
    FuriString* result_path = furi_string_alloc();
    FuriString* start_path = furi_string_alloc_set_str("/ext");

    FileBrowser* fb = file_browser_alloc(result_path);
    View* view = file_browser_get_view(fb);
    FuriTimer* scroll_timer = find_last_timer();
    assert(scroll_timer->type == FuriTimerTypeOnce);
    assert(!scroll_timer->armed);

    file_browser_configure(fb, "*", "/ext", true, true, NULL, false);
    file_browser_start(fb, start_path);
    assert(g_last_worker != NULL);

    /* Enter view */
    test_view_enter(view);
    assert(scroll_timer->armed && scroll_timer->ticks == 333);

    /* Simulate async folder open + list load with 1 short file and 1 long file */
    g_last_worker->folder_cb(g_last_worker->context, 2, 0, true);
    g_last_worker->list_cb(g_last_worker->context, 0);
    FuriString* p0 = furi_string_alloc_set_str("/ext/a_short.txt");
    FuriString* p1 =
        furi_string_alloc_set_str("/ext/b_very_long_filename_that_definitely_overflows_110px.txt");
    g_last_worker->item_cb(g_last_worker->context, p0, false, false);
    g_last_worker->item_cb(g_last_worker->context, p1, false, false);
    g_last_worker->item_cb(g_last_worker->context, NULL, false, true);

    /* Selected item 0 is short -> 1 check tick with 0 redraws, timer disarms */
    assert(scroll_timer->armed && scroll_timer->ticks == 333);
    uint32_t redraws_before = g_gui_redraw_count;
    uint32_t commits_before = g_canvas_commit_count;
    assert(test_timer_fire(scroll_timer));
    assert(g_gui_redraw_count == redraws_before);
    assert(g_canvas_commit_count == commits_before);
    assert(!scroll_timer->armed);

    /* Press Down -> selects overflowing file 1 -> arms timer */
    test_view_input(view, InputKeyDown, InputTypeShort);
    assert(scroll_timer->armed && scroll_timer->ticks == 333);
    char frame0[256];
    snprintf(frame0, sizeof(frame0), "%s", g_drawn_texts[1].text);

    /* SCROLL_DELAY == 2: ticks 1 & 2 stay at offset 0, tick 3 shifts text */
    assert(test_timer_fire(scroll_timer));
    assert(scroll_timer->armed);
    assert(strcmp(frame0, g_drawn_texts[1].text) == 0);

    assert(test_timer_fire(scroll_timer));
    assert(scroll_timer->armed);
    assert(strcmp(frame0, g_drawn_texts[1].text) == 0);

    assert(test_timer_fire(scroll_timer));
    assert(scroll_timer->armed);
    assert(strcmp(frame0, g_drawn_texts[1].text) != 0);

    /* Press Up -> back to short file 0 -> disarms cleanly with 0 redraws */
    test_view_input(view, InputKeyUp, InputTypeShort);
    assert(scroll_timer->armed);
    redraws_before = g_gui_redraw_count;
    assert(test_timer_fire(scroll_timer));
    assert(g_gui_redraw_count == redraws_before);
    assert(!scroll_timer->armed);

    test_view_exit(view);
    assert(!scroll_timer->armed);

    furi_string_free(p0);
    furi_string_free(p1);
    file_browser_stop(fb);
    file_browser_free(fb);
    furi_string_free(result_path);
    furi_string_free(start_path);
    printf("PASS test_file_browser\n");
}

/* ---------------- Test 3: Menu (built-in List & plugin style) ---------------- */

static void test_plugin_draw(Canvas* canvas, MenuModel* model, const MenuStyleHelpers* helpers) {
    size_t pos = helpers->get_position(model);
    const MenuItem* item = helpers->get_item(model, pos);
    FuriString* name = furi_string_alloc();
    helpers->get_name(item, name, false);
    size_t sc = helpers->scroll_counter(model, true);
    canvas_set_font(canvas, FontPrimary);
    elements_scrollable_text_line_centered(canvas, 64, 32, 60, name, sc, false, true);
    furi_string_free(name);
}

static void
    test_plugin_input(const InputEvent* event, MenuModel* model, const MenuStyleHelpers* helpers) {
    size_t count = helpers->items_count(model);
    size_t pos = helpers->get_position(model);
    if(event->key == InputKeyRight && count > 0) {
        helpers->set_position(model, (pos + 1) % count);
    }
}

static void test_menu(void) {
    momentum_settings.menu_style = MenuStyleList;
    Menu* menu = menu_alloc();
    View* view = menu_get_view(menu);
    FuriTimer* scroll_timer = find_last_timer();
    assert(scroll_timer->type == FuriTimerTypeOnce);
    assert(!scroll_timer->armed);

    /* Item 0 fits, Item 1 overflows even though it's drawn as neighbor row i==2 */
    menu_add_item(menu, "Apps", NULL, 0, NULL, NULL);
    menu_add_item(menu, "VeryLongMenuItemLabelThatOverflowsNinetyEightPx", NULL, 1, NULL, NULL);
    menu_add_item(menu, "NFC", NULL, 2, NULL, NULL);

    /* Enter on fitting item 0 -> unselected overflowing neighbor MUST NOT trigger scroll */
    g_gui_redraw_count = 0;
    g_canvas_commit_count = 0;
    test_view_enter(view);
    assert(g_gui_redraw_count == 1);
    assert(scroll_timer->armed && scroll_timer->ticks == 333);

    assert(test_timer_fire(scroll_timer));
    assert(g_gui_redraw_count == 1);
    assert(g_canvas_commit_count == 1);
    assert(!scroll_timer->armed);

    /* Down to overflowing item 1 -> scrolls after 1-tick delay */
    test_view_input(view, InputKeyDown, InputTypeShort);
    assert(scroll_timer->armed && scroll_timer->ticks == 333);
    char frame0[256];
    snprintf(frame0, sizeof(frame0), "%s", g_drawn_texts[1].text);

    assert(test_timer_fire(scroll_timer));
    assert(scroll_timer->armed);
    assert(strcmp(frame0, g_drawn_texts[1].text) == 0);

    assert(test_timer_fire(scroll_timer));
    assert(scroll_timer->armed);
    assert(strcmp(frame0, g_drawn_texts[1].text) != 0);

    /* menu_set_selected_item back to item 2 ("NFC") -> disarms cleanly */
    menu_set_selected_item(menu, 2);
    assert(scroll_timer->armed);
    uint32_t redraws_before = g_gui_redraw_count;
    assert(test_timer_fire(scroll_timer));
    assert(g_gui_redraw_count == redraws_before);
    assert(!scroll_timer->armed);

    /* Test plugin draw & input pass */
    static const MenuStylePlugin mock_plugin = {
        .draw = test_plugin_draw,
        .input = test_plugin_input,
    };
    g_mock_plugin = &mock_plugin;
    momentum_settings.menu_style = MenuStyleWii;

    /* Re-enter menu -> requests plugin -> run worker synchronously */
    menu_set_selected_item(menu, 0); /* "Apps" fits in 60px */
    test_view_enter(view);
    assert(g_last_thread != NULL);
    g_last_thread->cb(g_last_thread->context);

    /* Plugin loaded and drew fitting item 0 -> timer armed, 1 check tick disarms with 0 redraws */
    assert(scroll_timer->armed && scroll_timer->ticks == 333);
    redraws_before = g_gui_redraw_count;
    assert(test_timer_fire(scroll_timer));
    assert(g_gui_redraw_count == redraws_before);
    assert(!scroll_timer->armed);

    /* Plugin input Right -> selects overflowing item 1 -> arms timer and scrolls! */
    test_view_input(view, InputKeyRight, InputTypeShort);
    assert(scroll_timer->armed && scroll_timer->ticks == 333);
    redraws_before = g_gui_redraw_count;
    assert(test_timer_fire(scroll_timer));
    assert(g_gui_redraw_count == redraws_before + 1);
    assert(scroll_timer->armed);

    test_view_exit(view);
    assert(!scroll_timer->armed);

    /* menu_set_selected_item while exited must not arm timer */
    menu_set_selected_item(menu, 1);
    assert(!scroll_timer->armed);

    g_mock_plugin = NULL;
    momentum_settings.menu_style = MenuStyleList;
    menu_free(menu);
    printf("PASS test_menu\n");
}

/* ---------------- Test 4: ArchiveBrowserView ---------------- */

static void test_archive_browser_view(void) {
    ArchiveApp archive;
    memset(&archive, 0, sizeof(archive));

    ArchiveBrowserView* browser = browser_alloc();
    archive.browser = browser;
    View* view = archive_browser_get_view(browser);
    FuriTimer* scroll_timer = find_last_timer();
    assert(scroll_timer->type == FuriTimerTypeOnce);
    assert(!scroll_timer->armed);

    /* Populate model with 1 short file and 1 long file */
    with_view_model(
        view,
        ArchiveBrowserViewModel * model,
        {
            model->archive = &archive;
            model->tab_idx = ArchiveTabBrowser;
            model->item_cnt = 2;
            model->item_idx = 0;

            ArchiveFile_t f0;
            ArchiveFile_t_init(&f0);
            furi_string_set_str(f0.path, "/ext/short.sub");
            f0.type = ArchiveFileTypeSubGhz;
            files_array_push_back(model->files, f0);
            ArchiveFile_t_clear(&f0);

            ArchiveFile_t f1;
            ArchiveFile_t_init(&f1);
            furi_string_set_str(
                f1.path, "/ext/very_long_archive_filename_that_overflows_list_width.sub");
            f1.type = ArchiveFileTypeSubGhz;
            files_array_push_back(model->files, f1);
            ArchiveFile_t_clear(&f1);
        },
        false);

    /* Case A: short path ("Browser" because is_root=true) and short file 0 -> 0 idle redraws */
    browser->is_root = true;
    browser->path_changed = true;
    g_gui_redraw_count = 0;
    g_canvas_commit_count = 0;
    test_view_enter(view);
    assert(g_gui_redraw_count == 1);
    assert(scroll_timer->armed && scroll_timer->ticks == 333);

    assert(test_timer_fire(scroll_timer));
    assert(g_gui_redraw_count == 1);
    assert(g_canvas_commit_count == 1);
    assert(!scroll_timer->armed);

    /* Case B: Down to overflowing file 1 -> scrolls with SCROLL_DELAY == 2 */
    test_view_input(view, InputKeyDown, InputTypeShort);
    assert(scroll_timer->armed && scroll_timer->ticks == 333);
    assert(test_timer_fire(scroll_timer));
    assert(scroll_timer->armed);
    assert(test_timer_fire(scroll_timer));
    assert(scroll_timer->armed);
    assert(test_timer_fire(scroll_timer));
    assert(scroll_timer->armed);

    /* Case C: Up back to short file 0, but long formatted_path (> 45px) -> scrolls! */
    browser->is_root = false;
    furi_string_set_str(browser->path, "/ext/very_long_directory_path_name");
    browser->path_changed = true;
    test_view_input(view, InputKeyUp, InputTypeShort);
    assert(scroll_timer->armed);
    uint32_t redraws_before = g_gui_redraw_count;
    assert(test_timer_fire(scroll_timer));
    assert(g_gui_redraw_count == redraws_before + 1);
    assert(scroll_timer->armed);

    /* Case D: Open context menu (model->menu = true) on short file 0 with long path -> path doesn't scroll -> disarms! */
    with_view_model(view, ArchiveBrowserViewModel * model, { model->menu = true; }, true);
    redraws_before = g_gui_redraw_count;
    assert(test_timer_fire(scroll_timer));
    assert(g_gui_redraw_count == redraws_before);
    assert(!scroll_timer->armed);

    test_view_exit(view);
    assert(!scroll_timer->armed);

    browser_free(browser);
    printf("PASS test_archive_browser_view\n");
}

/* ---------------- Test 5: ButtonMenu ---------------- */

static void test_button_menu(void) {
    g_gui_redraw_count = 0;
    g_canvas_commit_count = 0;

    ButtonMenu* bm = button_menu_alloc();
    View* view = button_menu_get_view(bm);
    FuriTimer* scroll_timer = find_last_timer();

    /* One-shot timer, NOT started at alloc; 0 wakeups before enter */
    assert(scroll_timer->type == FuriTimerTypeOnce);
    assert(!scroll_timer->armed);
    assert(scroll_timer->start_count == 0);
    assert(!test_timer_fire(scroll_timer));

    /* Mutations while inactive must NOT arm timer */
    button_menu_set_header(bm, "Remote");
    assert(!scroll_timer->armed);
    button_menu_add_item(bm, "Power", 0, NULL, ButtonMenuItemTypeCommon, NULL);
    assert(!scroll_timer->armed);
    button_menu_add_item(
        bm, "VeryLongButtonLabelThatOverflows56Px", 1, NULL, ButtonMenuItemTypeCommon, NULL);
    assert(!scroll_timer->armed);
    button_menu_add_item(bm, "Mute", 2, NULL, ButtonMenuItemTypeControl, NULL);
    assert(!scroll_timer->armed);
    button_menu_set_selected_item(bm, 1);
    assert(!scroll_timer->armed);
    button_menu_set_selected_item(bm, 0);
    assert(!scroll_timer->armed);

    /* Enter view on fitting header + fitting item 0 (unselected item 1 overflows) */
    g_gui_redraw_count = 0;
    g_canvas_commit_count = 0;
    test_view_enter(view);
    assert(g_gui_redraw_count == 1);
    assert(g_canvas_commit_count == 1);
    assert(scroll_timer->armed && scroll_timer->ticks == 333);

    /* First one-shot tick fires: scroll_needed is false -> 0 redraws, timer disarms */
    assert(test_timer_fire(scroll_timer));
    assert(g_gui_redraw_count == 1);
    assert(g_canvas_commit_count == 1);
    assert(!scroll_timer->armed);

    /* Idle: 0 further wakeups */
    assert(!test_timer_fire(scroll_timer));

    /* Navigate Down to overflowing item 1 -> arms timer and scrolls at 333 ms */
    test_view_input(view, InputKeyDown, InputTypeShort);
    assert(scroll_timer->armed && scroll_timer->ticks == 333);
    /* g_drawn_texts: [0]=header, [1]=item0, [2]=item1 (selected, overflowing) */
    assert(g_drawn_text_count >= 3);
    char item_frame0[256];
    snprintf(item_frame0, sizeof(item_frame0), "%s", g_drawn_texts[2].text);

    uint32_t redraws_before = g_gui_redraw_count;
    assert(test_timer_fire(scroll_timer));
    assert(g_gui_redraw_count == redraws_before + 1);
    assert(scroll_timer->armed && scroll_timer->ticks == 333);
    /* ButtonMenu has no initial delay: scroll_counter=1 shifts immediately */
    assert(strcmp(item_frame0, g_drawn_texts[2].text) != 0);

    /* Second tick advances further */
    char item_frame1[256];
    snprintf(item_frame1, sizeof(item_frame1), "%s", g_drawn_texts[2].text);
    assert(test_timer_fire(scroll_timer));
    assert(g_gui_redraw_count == redraws_before + 2);
    assert(scroll_timer->armed);
    assert(strcmp(item_frame1, g_drawn_texts[2].text) != 0);

    /* Navigate Down to fitting item 2 -> resets scroll_counter and disarms after 1 check tick */
    test_view_input(view, InputKeyDown, InputTypeShort);
    assert(scroll_timer->armed);
    redraws_before = g_gui_redraw_count;
    assert(test_timer_fire(scroll_timer));
    assert(g_gui_redraw_count == redraws_before);
    assert(!scroll_timer->armed);

    /* Navigate Up back to overflowing item 1 -> scroll_counter was reset to 0 (starts at frame0) */
    test_view_input(view, InputKeyUp, InputTypeShort);
    assert(scroll_timer->armed && scroll_timer->ticks == 333);
    assert(strcmp(item_frame0, g_drawn_texts[2].text) == 0);

    /* Advance scroll on item 1, then re-select item 1 via button_menu_set_selected_item -> resets counter */
    assert(test_timer_fire(scroll_timer));
    assert(strcmp(item_frame0, g_drawn_texts[2].text) != 0);
    button_menu_set_selected_item(bm, 1);
    assert(scroll_timer->armed && scroll_timer->ticks == 333);
    assert(strcmp(item_frame0, g_drawn_texts[2].text) == 0);

    /* Select fitting item 0 -> disarms cleanly */
    button_menu_set_selected_item(bm, 0);
    assert(scroll_timer->armed);
    redraws_before = g_gui_redraw_count;
    assert(test_timer_fire(scroll_timer));
    assert(g_gui_redraw_count == redraws_before);
    assert(!scroll_timer->armed);

    /* Live button_menu_set_header with overflowing header while active -> re-arms and scrolls */
    button_menu_set_header(bm, "VeryLongRemoteHeaderNameThatOverflows56Px");
    assert(scroll_timer->armed && scroll_timer->ticks == 333);
    char hdr_frame0[256];
    snprintf(hdr_frame0, sizeof(hdr_frame0), "%s", g_drawn_texts[0].text);

    redraws_before = g_gui_redraw_count;
    assert(test_timer_fire(scroll_timer));
    assert(g_gui_redraw_count == redraws_before + 1);
    assert(scroll_timer->armed && scroll_timer->ticks == 333);
    assert(strcmp(hdr_frame0, g_drawn_texts[0].text) != 0);

    /* Live button_menu_set_header back to short header -> disarms after 1 check tick */
    button_menu_set_header(bm, "TV");
    assert(scroll_timer->armed);
    redraws_before = g_gui_redraw_count;
    assert(test_timer_fire(scroll_timer));
    assert(g_gui_redraw_count == redraws_before);
    assert(!scroll_timer->armed);

    /* Reset clears scroll_needed; adding an overflowing first item while active re-arms and scrolls */
    button_menu_reset(bm);
    assert(!scroll_timer->armed);
    button_menu_add_item(
        bm, "OverflowingFirstItemAddedWhileActive", 10, NULL, ButtonMenuItemTypeCommon, NULL);
    assert(scroll_timer->armed && scroll_timer->ticks == 333);
    redraws_before = g_gui_redraw_count;
    assert(test_timer_fire(scroll_timer));
    assert(g_gui_redraw_count == redraws_before + 1);
    assert(scroll_timer->armed);

    /* Exit view -> immediately stops timer, 0 wakeups after exit */
    uint32_t fires_at_exit = scroll_timer->fire_count;
    test_view_exit(view);
    assert(!scroll_timer->armed);
    assert(!test_timer_fire(scroll_timer));
    assert(scroll_timer->fire_count == fires_at_exit);

    /* Mutations after exit must not re-arm timer */
    button_menu_set_header(bm, "AnotherVeryLongHeaderAfterExit");
    assert(!scroll_timer->armed);
    button_menu_add_item(bm, "Extra", 11, NULL, ButtonMenuItemTypeCommon, NULL);
    assert(!scroll_timer->armed);
    button_menu_set_selected_item(bm, 10);
    assert(!scroll_timer->armed);

    button_menu_free(bm);
    printf("PASS test_button_menu\n");
}

int main(void) {
    init_test_canvas(&g_canvas);

    test_variable_item_list();
    test_file_browser();
    test_menu();
    test_archive_browser_view();
    test_button_menu();

    CanvasCallbackPairArray_clear(g_canvas.canvas_callback_pair);
    furi_mutex_free(g_canvas.mutex);

    printf("ALL scroll_timers tests passed!\n");
    return 0;
}
