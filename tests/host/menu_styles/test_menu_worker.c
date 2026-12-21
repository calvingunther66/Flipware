/* Host test for Menu's asynchronous style plugin worker thread under ASan + UBSan.
 * Compiles applications/services/gui/modules/menu.c directly with pthread-backed
 * FuriThread and locking ViewModel stubs.
 */
#define _POSIX_C_SOURCE 200809L

#include <assert.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <furi.h>
#include <gui/canvas.h>
#include <gui/elements.h>
#include <gui/icon_animation.h>
#include <gui/view.h>
#include <momentum/momentum.h>
#include <flipper_application/plugins/plugin_manager.h>
#include <loader/firmware_api/firmware_api.h>
#include <assets_icons.h>

#include "menu.h"
#include "menu_style_plugin.h"

/* ---------------- Global test state ---------------- */

MomentumSettings momentum_settings = {.menu_style = MenuStyleList};
const Icon A_Plugins_14 = {.width = 14, .height = 14};
const ElfApiInterface* firmware_api_interface = NULL;

static pthread_t g_main_thread;
static _Thread_local int tls_model_lock_depth = 0;
static _Atomic int g_load_calls_total = 0;
static _Atomic int g_load_calls_on_main = 0;
static _Atomic int g_load_while_locked = 0;
static _Atomic int g_free_while_locked = 0;
static _Atomic int g_live_plugin_managers = 0;
static _Atomic int g_view_updates = 0;
static _Atomic int g_load_delay_ms = 0;
static _Atomic bool g_simulate_load_fail = false;

static _Atomic int g_list_draw_calls = 0;
static _Atomic int g_dsi_draw_calls = 0;
static _Atomic int g_dsi_input_calls = 0;
static _Atomic int g_wii_draw_calls = 0;
static _Atomic int g_wii_input_calls = 0;
static _Atomic int g_ps4_draw_calls = 0;
static _Atomic int g_ps4_input_calls = 0;

static uint64_t now_us(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000ULL + (uint64_t)ts.tv_nsec / 1000ULL;
}

static void sleep_ms(int ms) {
    if(ms <= 0) return;
    struct timespec ts = {
        .tv_sec = ms / 1000,
        .tv_nsec = (long)(ms % 1000) * 1000000L,
    };
    nanosleep(&ts, NULL);
}

/* ---------------- Fake style plugins ---------------- */

static void dsi_draw(Canvas* canvas, MenuModel* model, const MenuStyleHelpers* helpers) {
    (void)canvas;
    (void)model;
    (void)helpers;
    atomic_fetch_add(&g_dsi_draw_calls, 1);
}

static void dsi_input(const InputEvent* event, MenuModel* model, const MenuStyleHelpers* helpers) {
    (void)event;
    (void)model;
    (void)helpers;
    atomic_fetch_add(&g_dsi_input_calls, 1);
}

static void wii_draw(Canvas* canvas, MenuModel* model, const MenuStyleHelpers* helpers) {
    (void)canvas;
    (void)model;
    (void)helpers;
    atomic_fetch_add(&g_wii_draw_calls, 1);
}

static void wii_input(const InputEvent* event, MenuModel* model, const MenuStyleHelpers* helpers) {
    (void)event;
    (void)model;
    (void)helpers;
    atomic_fetch_add(&g_wii_input_calls, 1);
}

static void ps4_draw(Canvas* canvas, MenuModel* model, const MenuStyleHelpers* helpers) {
    (void)canvas;
    (void)model;
    (void)helpers;
    atomic_fetch_add(&g_ps4_draw_calls, 1);
}

static void ps4_input(const InputEvent* event, MenuModel* model, const MenuStyleHelpers* helpers) {
    (void)event;
    (void)model;
    (void)helpers;
    atomic_fetch_add(&g_ps4_input_calls, 1);
}

static const MenuStylePlugin g_dsi_plugin = {.draw = dsi_draw, .input = dsi_input};
static const MenuStylePlugin g_wii_plugin = {.draw = wii_draw, .input = wii_input};
static const MenuStylePlugin g_ps4_plugin = {.draw = ps4_draw, .input = ps4_input};

/* ---------------- FuriThread pthread implementation ---------------- */

struct FuriThread {
    pthread_t pthread;
    FuriThreadCallback callback;
    void* context;
    pthread_mutex_t flag_mutex;
    pthread_cond_t flag_cond;
    uint32_t flags;
    bool started;
};

static _Thread_local FuriThread* tls_current_thread = NULL;

static void* thread_trampoline(void* arg) {
    FuriThread* t = arg;
    tls_current_thread = t;
    t->callback(t->context);
    return NULL;
}

FuriThread* furi_thread_alloc_ex(
    const char* name,
    uint32_t stack_size,
    FuriThreadCallback callback,
    void* context) {
    (void)name;
    assert(stack_size >= 1024 && stack_size <= 4096);
    FuriThread* t = calloc(1, sizeof(FuriThread));
    t->callback = callback;
    t->context = context;
    pthread_mutex_init(&t->flag_mutex, NULL);
    pthread_cond_init(&t->flag_cond, NULL);
    return t;
}

void furi_thread_start(FuriThread* thread) {
    assert(thread && !thread->started);
    thread->started = true;
    int rc = pthread_create(&thread->pthread, NULL, thread_trampoline, thread);
    assert(rc == 0);
}

bool furi_thread_join(FuriThread* thread) {
    assert(thread && thread->started);
    int rc = pthread_join(thread->pthread, NULL);
    assert(rc == 0);
    thread->started = false;
    return true;
}

void furi_thread_free(FuriThread* thread) {
    assert(thread && !thread->started);
    pthread_cond_destroy(&thread->flag_cond);
    pthread_mutex_destroy(&thread->flag_mutex);
    free(thread);
}

FuriThreadId furi_thread_get_id(FuriThread* thread) {
    assert(thread);
    return (FuriThreadId)thread;
}

uint32_t furi_thread_flags_set(FuriThreadId thread_id, uint32_t flags) {
    FuriThread* t = (FuriThread*)thread_id;
    assert(t);
    pthread_mutex_lock(&t->flag_mutex);
    t->flags |= flags;
    uint32_t res = t->flags;
    pthread_cond_broadcast(&t->flag_cond);
    pthread_mutex_unlock(&t->flag_mutex);
    return res;
}

uint32_t furi_thread_flags_wait(uint32_t flags, uint32_t options, uint32_t timeout) {
    (void)timeout;
    FuriThread* t = tls_current_thread;
    assert(t);
    pthread_mutex_lock(&t->flag_mutex);
    while((t->flags & flags) == 0) {
        pthread_cond_wait(&t->flag_cond, &t->flag_mutex);
    }
    uint32_t res = t->flags & flags;
    if((options & FuriFlagNoClear) == 0) {
        t->flags &= ~res;
    }
    pthread_mutex_unlock(&t->flag_mutex);
    return res;
}

/* ---------------- Timer / Record / Canvas / Icon stubs ---------------- */

struct FuriTimer {
    int dummy;
};

FuriTimer* furi_timer_alloc(FuriTimerCallback func, FuriTimerType type, void* context) {
    (void)func;
    (void)type;
    (void)context;
    return calloc(1, sizeof(FuriTimer));
}
void furi_timer_free(FuriTimer* timer) {
    free(timer);
}
void furi_timer_start(FuriTimer* timer, uint32_t ticks) {
    (void)timer;
    (void)ticks;
}
void furi_timer_stop(FuriTimer* timer) {
    (void)timer;
}

void* furi_record_open(const char* name) {
    (void)name;
    return NULL;
}
void furi_record_close(const char* name) {
    (void)name;
}

struct Canvas {
    int dummy;
};
void canvas_clear(Canvas* canvas) {
    (void)canvas;
}
void canvas_set_font(Canvas* canvas, Font font) {
    (void)canvas;
    (void)font;
}
void canvas_draw_str(Canvas* canvas, int32_t x, int32_t y, const char* str) {
    (void)canvas;
    (void)x;
    (void)y;
    (void)str;
}
void canvas_set_orientation(Canvas* canvas, CanvasOrientation orientation) {
    (void)canvas;
    (void)orientation;
}
void canvas_draw_icon_animation(Canvas* canvas, int32_t x, int32_t y, IconAnimation* icon) {
    (void)canvas;
    (void)x;
    (void)y;
    (void)icon;
}
void canvas_draw_icon_animation_ex(
    Canvas* canvas,
    int32_t x,
    int32_t y,
    size_t width_scale,
    size_t height_scale,
    IconAnimation* icon) {
    (void)canvas;
    (void)x;
    (void)y;
    (void)width_scale;
    (void)height_scale;
    (void)icon;
}

void elements_scrollable_text_line(
    Canvas* canvas,
    uint8_t x,
    uint8_t y,
    uint8_t width,
    FuriString* string,
    size_t scroll,
    bool ellipsis) {
    (void)canvas;
    (void)x;
    (void)y;
    (void)width;
    (void)string;
    (void)scroll;
    (void)ellipsis;
}
void elements_frame(Canvas* canvas, uint8_t x, uint8_t y, uint8_t width, uint8_t height) {
    (void)canvas;
    (void)x;
    (void)y;
    (void)width;
    (void)height;
    atomic_fetch_add(&g_list_draw_calls, 1);
}
void elements_scrollbar(Canvas* canvas, size_t pos, size_t total) {
    (void)canvas;
    (void)pos;
    (void)total;
}

IconAnimation* icon_animation_alloc(const Icon* icon) {
    IconAnimation* anim = calloc(1, sizeof(IconAnimation));
    anim->icon = icon;
    return anim;
}
void icon_animation_free(IconAnimation* instance) {
    free(instance);
}
void icon_animation_start(IconAnimation* instance) {
    (void)instance;
}
void icon_animation_stop(IconAnimation* instance) {
    (void)instance;
}

/* ---------------- Locking View implementation ---------------- */

struct View {
    void* context;
    void* model;
    pthread_mutex_t model_mutex;
    ViewDrawCallback draw_callback;
    ViewInputCallback input_callback;
    ViewCallback enter_callback;
    ViewCallback exit_callback;
};

View* view_alloc(void) {
    View* view = calloc(1, sizeof(View));
    pthread_mutexattr_t attr;
    pthread_mutexattr_init(&attr);
    pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&view->model_mutex, &attr);
    pthread_mutexattr_destroy(&attr);
    return view;
}

void view_free(View* view) {
    pthread_mutex_destroy(&view->model_mutex);
    free(view->model);
    free(view);
}

void view_set_context(View* view, void* context) {
    view->context = context;
}
void view_allocate_model(View* view, ViewModelType type, size_t size) {
    assert(type == ViewModelTypeLocking);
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
    pthread_mutex_lock(&view->model_mutex);
    tls_model_lock_depth++;
    return view->model;
}

void view_commit_model(View* view, bool update) {
    tls_model_lock_depth--;
    pthread_mutex_unlock(&view->model_mutex);
    if(update) {
        atomic_fetch_add(&g_view_updates, 1);
    }
}

static void view_draw_sim(View* view) {
    Canvas canvas = {0};
    void* model = view_get_model(view);
    view->draw_callback(&canvas, model);
    view_commit_model(view, false);
}

static bool view_input_sim(View* view, InputEvent* event) {
    return view->input_callback(event, view->context);
}

static void view_enter_sim(View* view) {
    view->enter_callback(view->context);
}

static void view_exit_sim(View* view) {
    view->exit_callback(view->context);
}

/* ---------------- Mock PluginManager ---------------- */

struct PluginManager {
    const MenuStylePlugin* ep;
    uint32_t count;
};

PluginManager* plugin_manager_alloc(
    const char* application_id,
    uint32_t api_version,
    const ElfApiInterface* api_interface) {
    (void)api_interface;
    assert(strcmp(application_id, MENU_STYLE_PLUGIN_APP_ID) == 0);
    assert(api_version == MENU_STYLE_PLUGIN_API_VERSION);
    atomic_fetch_add(&g_live_plugin_managers, 1);
    return calloc(1, sizeof(PluginManager));
}

void plugin_manager_free(PluginManager* manager) {
    assert(manager);
    if(tls_model_lock_depth != 0) {
        atomic_fetch_add(&g_free_while_locked, 1);
    }
    atomic_fetch_sub(&g_live_plugin_managers, 1);
    free(manager);
}

PluginManagerError plugin_manager_load_single(PluginManager* manager, const char* path) {
    atomic_fetch_add(&g_load_calls_total, 1);
    if(pthread_equal(pthread_self(), g_main_thread)) {
        atomic_fetch_add(&g_load_calls_on_main, 1);
    }
    if(tls_model_lock_depth != 0) {
        atomic_fetch_add(&g_load_while_locked, 1);
    }

    sleep_ms(atomic_load(&g_load_delay_ms));

    if(atomic_load(&g_simulate_load_fail)) {
        return PluginManagerErrorLoaderError;
    }

    if(strstr(path, "menu_style_dsi.fal")) {
        manager->ep = &g_dsi_plugin;
        manager->count = 1;
        return PluginManagerErrorNone;
    } else if(strstr(path, "menu_style_wii.fal")) {
        manager->ep = &g_wii_plugin;
        manager->count = 1;
        return PluginManagerErrorNone;
    } else if(strstr(path, "menu_style_ps4.fal")) {
        manager->ep = &g_ps4_plugin;
        manager->count = 1;
        return PluginManagerErrorNone;
    }

    return PluginManagerErrorLoaderError;
}

uint32_t plugin_manager_get_count(PluginManager* manager) {
    return manager->count;
}

const void* plugin_manager_get_ep(PluginManager* manager, uint32_t index) {
    assert(index < manager->count);
    return manager->ep;
}

/* Include the real firmware menu.c under test */
#include "menu.c"

/* ---------------- Helpers ---------------- */

static void reset_counters(void) {
    atomic_store(&g_load_calls_total, 0);
    atomic_store(&g_load_calls_on_main, 0);
    atomic_store(&g_load_while_locked, 0);
    atomic_store(&g_free_while_locked, 0);
    atomic_store(&g_view_updates, 0);
    atomic_store(&g_list_draw_calls, 0);
    atomic_store(&g_dsi_draw_calls, 0);
    atomic_store(&g_dsi_input_calls, 0);
    atomic_store(&g_wii_draw_calls, 0);
    atomic_store(&g_wii_input_calls, 0);
    atomic_store(&g_ps4_draw_calls, 0);
    atomic_store(&g_ps4_input_calls, 0);
}

static bool wait_for_updates(int target_updates, int timeout_ms) {
    uint64_t deadline = now_us() + (uint64_t)timeout_ms * 1000ULL;
    while(now_us() < deadline) {
        if(atomic_load(&g_view_updates) >= target_updates) return true;
        sleep_ms(1);
    }
    return atomic_load(&g_view_updates) >= target_updates;
}

static bool wait_for_live_pms(int target, int timeout_ms) {
    uint64_t deadline = now_us() + (uint64_t)timeout_ms * 1000ULL;
    while(now_us() < deadline) {
        if(atomic_load(&g_live_plugin_managers) == target) return true;
        sleep_ms(1);
    }
    return atomic_load(&g_live_plugin_managers) == target;
}

static bool wait_for_load_calls(int target, int timeout_ms) {
    uint64_t deadline = now_us() + (uint64_t)timeout_ms * 1000ULL;
    while(now_us() < deadline) {
        if(atomic_load(&g_load_calls_total) >= target) return true;
        sleep_ms(1);
    }
    return atomic_load(&g_load_calls_total) >= target;
}

/* ---------------- Test cases ---------------- */

static void test_enter_non_blocking_and_async_load(void) {
    reset_counters();
    atomic_store(&g_load_delay_ms, 30);
    atomic_store(&g_simulate_load_fail, false);
    momentum_settings.menu_style = MenuStyleDsi;

    Menu* menu = menu_alloc();
    menu_add_item(menu, "Apps", NULL, 0, NULL, NULL);
    menu_add_item(menu, "Settings", NULL, 1, NULL, NULL);
    View* view = menu_get_view(menu);

    int updates_before = atomic_load(&g_view_updates);
    uint64_t t0 = now_us();
    view_enter_sim(view);
    uint64_t elapsed_us = now_us() - t0;

    /* menu_enter must return immediately without blocking on 30 ms SD load */
    assert(elapsed_us < 10000);
    assert(atomic_load(&g_load_calls_on_main) == 0);

    /* While plugin is still loading, draw falls back to resident MenuStyleList */
    view_draw_sim(view);
    assert(atomic_load(&g_list_draw_calls) == 1);
    assert(atomic_load(&g_dsi_draw_calls) == 0);

    /* Wait for worker to finish loading and trigger redraw (+1 from enter, +1 from worker) */
    assert(wait_for_updates(updates_before + 2, 500));
    assert(atomic_load(&g_load_calls_total) == 1);
    assert(atomic_load(&g_load_calls_on_main) == 0);
    assert(atomic_load(&g_load_while_locked) == 0);
    assert(atomic_load(&g_live_plugin_managers) == 1);

    /* Now draw and input dispatch to the loaded DSi plugin */
    view_draw_sim(view);
    assert(atomic_load(&g_dsi_draw_calls) == 1);

    InputEvent ev = {.key = InputKeyDown, .type = InputTypeShort};
    assert(view_input_sim(view, &ev));
    assert(atomic_load(&g_dsi_input_calls) == 1);

    view_exit_sim(view);
    menu_free(menu);
    assert(atomic_load(&g_live_plugin_managers) == 0);
    assert(atomic_load(&g_free_while_locked) == 0);
    printf(
        "ok: test_enter_non_blocking_and_async_load (menu_enter=%llu us)\n",
        (unsigned long long)elapsed_us);
}

static void test_input_style_switches(void) {
    reset_counters();
    atomic_store(&g_load_delay_ms, 25);
    atomic_store(&g_simulate_load_fail, false);
    momentum_settings.menu_style = MenuStyleList;

    Menu* menu = menu_alloc();
    menu_add_item(menu, "Apps", NULL, 0, NULL, NULL);
    menu_add_item(menu, "Settings", NULL, 1, NULL, NULL);
    View* view = menu_get_view(menu);

    view_enter_sim(view);
    view_draw_sim(view);
    assert(atomic_load(&g_list_draw_calls) == 1);
    assert(atomic_load(&g_live_plugin_managers) == 0);

    /* Switch List -> Wii while open */
    momentum_settings.menu_style = MenuStyleWii;
    int updates_before = atomic_load(&g_view_updates);
    InputEvent ev = {.key = InputKeyDown, .type = InputTypeShort};
    uint64_t t0 = now_us();
    assert(view_input_sim(view, &ev));
    uint64_t elapsed_us = now_us() - t0;

    assert(elapsed_us < 10000);
    assert(atomic_load(&g_load_calls_on_main) == 0);

    /* Wait for Wii plugin load + redraw */
    assert(wait_for_updates(updates_before + 2, 500));
    assert(atomic_load(&g_live_plugin_managers) == 1);
    view_draw_sim(view);
    assert(atomic_load(&g_wii_draw_calls) == 1);

    /* Switch Wii -> DSi while open */
    momentum_settings.menu_style = MenuStyleDsi;
    updates_before = atomic_load(&g_view_updates);
    assert(view_input_sim(view, &ev));
    assert(wait_for_updates(updates_before + 2, 500));
    assert(wait_for_live_pms(1, 200));
    view_draw_sim(view);
    assert(atomic_load(&g_dsi_draw_calls) == 1);

    /* Switch DSi -> List while open: clears model->style_plugin immediately */
    momentum_settings.menu_style = MenuStyleList;
    assert(view_input_sim(view, &ev));
    int list_before = atomic_load(&g_list_draw_calls);
    view_draw_sim(view);
    assert(atomic_load(&g_list_draw_calls) == list_before + 1);
    assert(atomic_load(&g_dsi_draw_calls) == 1);

    /* Worker asynchronously unloads superseded DSi PluginManager */
    assert(wait_for_live_pms(0, 500));
    assert(atomic_load(&g_load_while_locked) == 0);
    assert(atomic_load(&g_free_while_locked) == 0);

    menu_free(menu);
    assert(atomic_load(&g_live_plugin_managers) == 0);
    printf("ok: test_input_style_switches (menu_input=%llu us)\n", (unsigned long long)elapsed_us);
}

static void test_missing_plugin_fallback_and_single_retry(void) {
    reset_counters();
    atomic_store(&g_load_delay_ms, 5);
    atomic_store(&g_simulate_load_fail, true);
    momentum_settings.menu_style = MenuStyleDsi;

    Menu* menu = menu_alloc();
    menu_add_item(menu, "Apps", NULL, 0, NULL, NULL);
    menu_add_item(menu, "Settings", NULL, 1, NULL, NULL);
    View* view = menu_get_view(menu);

    view_enter_sim(view);
    assert(wait_for_load_calls(1, 500));
    sleep_ms(15);
    assert(atomic_load(&g_live_plugin_managers) == 0);

    /* Multiple input events must NOT re-trigger load after failure */
    InputEvent ev = {.key = InputKeyDown, .type = InputTypeShort};
    for(int i = 0; i < 5; i++) {
        assert(view_input_sim(view, &ev));
    }
    sleep_ms(20);
    assert(atomic_load(&g_load_calls_total) == 1);

    /* Resident List fallback still draws */
    view_draw_sim(view);
    assert(atomic_load(&g_list_draw_calls) == 1);
    assert(atomic_load(&g_dsi_draw_calls) == 0);

    /* Re-entering retries once */
    view_enter_sim(view);
    assert(wait_for_load_calls(2, 500));
    sleep_ms(15);
    assert(atomic_load(&g_load_calls_total) == 2);
    assert(atomic_load(&g_live_plugin_managers) == 0);

    menu_free(menu);
    assert(atomic_load(&g_live_plugin_managers) == 0);
    printf("ok: test_missing_plugin_fallback_and_single_retry\n");
}

static void test_rapid_open_close_stress(void) {
    reset_counters();
    atomic_store(&g_load_delay_ms, 2);
    atomic_store(&g_simulate_load_fail, false);

    const MenuStyle styles[] = {MenuStyleDsi, MenuStyleWii, MenuStylePs4, MenuStyleList};
    for(int i = 0; i < 40; i++) {
        momentum_settings.menu_style = styles[i % 4];
        Menu* menu = menu_alloc();
        menu_add_item(menu, "Apps", NULL, 0, NULL, NULL);
        menu_add_item(menu, "Settings", NULL, 1, NULL, NULL);
        View* view = menu_get_view(menu);

        view_enter_sim(view);
        view_draw_sim(view);

        momentum_settings.menu_style = styles[(i + 1) % 4];
        InputEvent ev = {.key = InputKeyDown, .type = InputTypeShort};
        view_input_sim(view, &ev);
        view_draw_sim(view);

        if(i % 3 == 0) {
            sleep_ms(1);
        }

        view_exit_sim(view);
        menu_free(menu);
        assert(atomic_load(&g_live_plugin_managers) == 0);
    }

    assert(atomic_load(&g_load_calls_on_main) == 0);
    assert(atomic_load(&g_load_while_locked) == 0);
    assert(atomic_load(&g_free_while_locked) == 0);
    printf("ok: test_rapid_open_close_stress (40 iterations)\n");
}

static void test_helper_input_horizontal(void) {
    momentum_settings.menu_style = MenuStyleList;

    /* Empty list must be a safe no-op */
    Menu* menu = menu_alloc();
    View* view = menu_get_view(menu);
    with_view_model(
        view,
        MenuModel * model,
        {
            menu_style_helpers.input_horizontal(model, InputKeyLeft);
            assert(model->position == 0);
            assert(model->vertical_offset == 0);
            menu_style_helpers.input_horizontal(model, InputKeyRight);
            assert(model->position == 0);
            assert(model->vertical_offset == 0);
        },
        false);

    /* Populate 10 items to exercise wrap-around and vertical_offset tracking */
    for(uint32_t i = 0; i < 10; i++) {
        menu_add_item(menu, "Item", NULL, i, NULL, NULL);
    }

    with_view_model(
        view,
        MenuModel * model,
        {
            /* Wrap-around Left from 0 -> count - 1 (9), vertical_offset -> count - 8 (2) */
            menu_style_helpers.input_horizontal(model, InputKeyLeft);
            assert(model->position == 9);
            assert(model->vertical_offset == 2);

            /* Wrap-around Right from 9 -> 0, vertical_offset -> 0 */
            menu_style_helpers.input_horizontal(model, InputKeyRight);
            assert(model->position == 0);
            assert(model->vertical_offset == 0);

            /* Unhandled keys leave state unchanged */
            menu_style_helpers.input_horizontal(model, InputKeyUp);
            menu_style_helpers.input_horizontal(model, InputKeyDown);
            assert(model->position == 0);
            assert(model->vertical_offset == 0);

            /* Step Right 0 -> 9 and verify vertical_offset increments at 7 and 8 */
            for(size_t step = 1; step <= 6; step++) {
                menu_style_helpers.input_horizontal(model, InputKeyRight);
                assert(model->position == step);
                assert(model->vertical_offset == 0);
            }
            menu_style_helpers.input_horizontal(model, InputKeyRight);
            assert(model->position == 7);
            assert(model->vertical_offset == 1);

            menu_style_helpers.input_horizontal(model, InputKeyRight);
            assert(model->position == 8);
            assert(model->vertical_offset == 2);

            menu_style_helpers.input_horizontal(model, InputKeyRight);
            assert(model->position == 9);
            assert(model->vertical_offset == 2);

            /* Step Left 9 -> 0 and verify vertical_offset decrements at 2 and 1 */
            for(size_t expected = 8; expected >= 3; expected--) {
                menu_style_helpers.input_horizontal(model, InputKeyLeft);
                assert(model->position == expected);
                assert(model->vertical_offset == 2);
            }
            menu_style_helpers.input_horizontal(model, InputKeyLeft);
            assert(model->position == 2);
            assert(model->vertical_offset == 1);

            menu_style_helpers.input_horizontal(model, InputKeyLeft);
            assert(model->position == 1);
            assert(model->vertical_offset == 0);

            menu_style_helpers.input_horizontal(model, InputKeyLeft);
            assert(model->position == 0);
            assert(model->vertical_offset == 0);
        },
        false);

    menu_free(menu);
    printf("ok: test_helper_input_horizontal\n");
}

static void test_helper_input_two_column(void) {
    momentum_settings.menu_style = MenuStyleList;

    /* Empty list must be a safe no-op for all heights including 0 */
    Menu* menu = menu_alloc();
    View* view = menu_get_view(menu);
    with_view_model(
        view,
        MenuModel * model,
        {
            menu_style_helpers.input_two_column(model, InputKeyUp, 8);
            menu_style_helpers.input_two_column(model, InputKeyDown, 8);
            menu_style_helpers.input_two_column(model, InputKeyLeft, 8);
            menu_style_helpers.input_two_column(model, InputKeyRight, 5);
            menu_style_helpers.input_two_column(model, InputKeyRight, 0);
            assert(model->position == 0);
        },
        false);

    /* Column height 8 (Compact) with 20 items: complete page 0 (0..15), incomplete page 1 (16..19) */
    for(uint32_t i = 0; i < 20; i++) {
        menu_add_item(menu, "Item", NULL, i, NULL, NULL);
    }

    with_view_model(
        view,
        MenuModel * model,
        {
            /* Zero column height guard on non-empty list */
            menu_style_helpers.input_two_column(model, InputKeyLeft, 0);
            menu_style_helpers.input_two_column(model, InputKeyRight, 0);
            menu_style_helpers.input_two_column(model, InputKeyDown, 0);
            menu_style_helpers.input_two_column(model, InputKeyUp, 0);
            assert(model->position == 0);

            /* Up/Down wrap-around */
            menu_style_helpers.input_two_column(model, InputKeyUp, 8);
            assert(model->position == 19);
            menu_style_helpers.input_two_column(model, InputKeyDown, 8);
            assert(model->position == 0);
            menu_style_helpers.input_two_column(model, InputKeyDown, 8);
            assert(model->position == 1);
            menu_style_helpers.input_two_column(model, InputKeyUp, 8);
            assert(model->position == 0);

            /* Column toggle on complete page (height 8) */
            menu_model_set_position(model, 2);
            menu_style_helpers.input_two_column(model, InputKeyRight, 8);
            assert(model->position == 10);
            menu_style_helpers.input_two_column(model, InputKeyLeft, 8);
            assert(model->position == 2);
            menu_style_helpers.input_two_column(model, InputKeyLeft, 8);
            assert(model->position == 10);
            menu_style_helpers.input_two_column(model, InputKeyRight, 8);
            assert(model->position == 2);

            /* Incomplete right column (17 + 8 = 25 >= 20 -> stays at 17) */
            menu_model_set_position(model, 17);
            menu_style_helpers.input_two_column(model, InputKeyRight, 8);
            assert(model->position == 17);
            menu_style_helpers.input_two_column(model, InputKeyLeft, 8);
            assert(model->position == 17);
        },
        false);

    menu_free(menu);

    /* Column height 5 (C64) with 12 items: complete page 0 (0..9), incomplete page 1 (10..11) */
    menu = menu_alloc();
    view = menu_get_view(menu);
    for(uint32_t i = 0; i < 12; i++) {
        menu_add_item(menu, "Item", NULL, i, NULL, NULL);
    }

    with_view_model(
        view,
        MenuModel * model,
        {
            /* Up/Down wrap-around */
            menu_style_helpers.input_two_column(model, InputKeyUp, 5);
            assert(model->position == 11);
            menu_style_helpers.input_two_column(model, InputKeyDown, 5);
            assert(model->position == 0);

            /* Column toggle on complete page (height 5) */
            menu_model_set_position(model, 2);
            menu_style_helpers.input_two_column(model, InputKeyRight, 5);
            assert(model->position == 7);
            menu_style_helpers.input_two_column(model, InputKeyLeft, 5);
            assert(model->position == 2);

            /* Incomplete right column (11 + 5 = 16 >= 12 -> stays at 11) */
            menu_model_set_position(model, 11);
            menu_style_helpers.input_two_column(model, InputKeyRight, 5);
            assert(model->position == 11);
            menu_style_helpers.input_two_column(model, InputKeyLeft, 5);
            assert(model->position == 11);
        },
        false);

    menu_free(menu);
    printf("ok: test_helper_input_two_column\n");
}

int main(void) {
    g_main_thread = pthread_self();
    test_enter_non_blocking_and_async_load();
    test_input_style_switches();
    test_missing_plugin_fallback_and_single_retry();
    test_rapid_open_close_stress();
    test_helper_input_horizontal();
    test_helper_input_two_column();
    return 0;
}
