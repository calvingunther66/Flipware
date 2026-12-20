// Host regression test for applications/system/hid_app/views/hid_tiktok.c:
// verifies that with_view_model is strictly scoped to HidTikTokModel updates
// (never held during HID HAL or FuriTimer calls, and skipped on InputTypeShort),
// that cursor reset / double-tap / pause sequences run via one-shot FuriTimer
// with exact packet timings, that a short press during cursor reset is queued
// without interleaving, and that exit / disconnect / long back / free stop the
// timer and release HID_MOUSE_BTN_LEFT if held.

#include <stdio.h>

#include "hid_tiktok.c"

struct Canvas {
    int unused;
};

struct Icon {
    int unused;
};

const Icon I_Ble_connected_15x15, I_Ble_disconnected_15x15, I_OutCircles_70x51,
    I_Pressed_Button_19x19, I_Pause_icon_9x9, I_S_UP_31x15, I_Arr_up_7x9, I_S_DOWN_31x15,
    I_Arr_dwn_7x9, I_S_LEFT_15x31, I_Voldwn_6x6, I_S_RIGHT_15x31, I_Volup_8x6, I_Like_def_11x9,
    I_Pin_back_arrow_10x8;

struct View {
    void* model;
    void* context;
    ViewDrawCallback draw_cb;
    ViewInputCallback input_cb;
    ViewCallback exit_cb;
};

struct FuriTimer {
    FuriTimerCallback cb;
    FuriTimerType type;
    void* context;
    bool running;
    uint32_t delay_ticks;
    uint32_t fire_time_ms;
    uint32_t stop_count;
};

struct FuriMutex {
    bool locked;
};

typedef enum {
    HidEvtMouseMove,
    HidEvtMouseScroll,
    HidEvtMousePress,
    HidEvtMouseRelease,
    HidEvtConsumerPress,
    HidEvtConsumerRelease,
    HidEvtConsumerReleaseAll,
} HidEvtKind;

typedef struct {
    HidEvtKind kind;
    uint32_t time_ms;
    int8_t dx;
    int8_t dy;
    int8_t delta;
    uint16_t code;
} HidEvt;

#define MAX_EVENTS 128

static HidEvt g_events[MAX_EVENTS];
static size_t g_event_count = 0;
static uint32_t g_now_ms = 0;
static int g_model_lock_depth = 0;
static uint32_t g_model_lock_count = 0;
static FuriTimer* g_active_timer = NULL;

static void reset_harness(void) {
    g_event_count = 0;
    g_now_ms = 0;
    g_model_lock_depth = 0;
    g_model_lock_count = 0;
}

static void record_event(HidEvt evt) {
    // View model mutex must NEVER be held when emitting HID packets.
    assert(g_model_lock_depth == 0);
    assert(g_event_count < MAX_EVENTS);
    evt.time_ms = g_now_ms;
    g_events[g_event_count++] = evt;
}

// Stubbed GUI / Canvas / View functions

void canvas_set_font(Canvas* canvas, Font font) {
    UNUSED(canvas);
    UNUSED(font);
}

void canvas_set_bitmap_mode(Canvas* canvas, bool alpha) {
    UNUSED(canvas);
    UNUSED(alpha);
}

void canvas_set_color(Canvas* canvas, Color color) {
    UNUSED(canvas);
    UNUSED(color);
}

void canvas_draw_icon(Canvas* canvas, int32_t x, int32_t y, const Icon* icon) {
    UNUSED(canvas);
    UNUSED(x);
    UNUSED(y);
    UNUSED(icon);
}

void elements_multiline_text_aligned(
    Canvas* canvas,
    uint8_t x,
    uint8_t y,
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

View* view_alloc(void) {
    return calloc(1, sizeof(View));
}

void view_free(View* view) {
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
    view->draw_cb = callback;
}

void view_set_input_callback(View* view, ViewInputCallback callback) {
    view->input_cb = callback;
}

void view_set_exit_callback(View* view, ViewCallback callback) {
    view->exit_cb = callback;
}

void view_set_previous_callback(View* view, ViewNavigationCallback callback) {
    UNUSED(view);
    UNUSED(callback);
}

void* view_get_model(View* view) {
    assert(g_model_lock_depth == 0);
    g_model_lock_depth++;
    g_model_lock_count++;
    return view->model;
}

void view_commit_model(View* view, bool update) {
    UNUSED(view);
    UNUSED(update);
    assert(g_model_lock_depth == 1);
    g_model_lock_depth--;
}

// Stubbed FuriTimer / FuriMutex / time functions

uint32_t furi_ms_to_ticks(uint32_t milliseconds) {
    return milliseconds; // 1000 Hz tick rate
}

FuriTimer* furi_timer_alloc(FuriTimerCallback func, FuriTimerType type, void* context) {
    assert(func != NULL);
    assert(type == FuriTimerTypeOnce);
    FuriTimer* timer = calloc(1, sizeof(FuriTimer));
    timer->cb = func;
    timer->type = type;
    timer->context = context;
    g_active_timer = timer;
    return timer;
}

void furi_timer_free(FuriTimer* instance) {
    assert(g_model_lock_depth == 0);
    assert(instance != NULL);
    if(g_active_timer == instance) {
        g_active_timer = NULL;
    }
    free(instance);
}

FuriStatus furi_timer_start(FuriTimer* instance, uint32_t ticks) {
    assert(g_model_lock_depth == 0);
    assert(instance != NULL);
    assert(ticks > 0);
    instance->running = true;
    instance->delay_ticks = ticks;
    instance->fire_time_ms = g_now_ms + ticks;
    return FuriStatusOk;
}

FuriStatus furi_timer_stop(FuriTimer* instance) {
    assert(g_model_lock_depth == 0);
    assert(instance != NULL);
    instance->running = false;
    instance->stop_count++;
    return FuriStatusOk;
}

FuriMutex* furi_mutex_alloc(FuriMutexType type) {
    assert(type == FuriMutexTypeNormal);
    return calloc(1, sizeof(FuriMutex));
}

void furi_mutex_free(FuriMutex* instance) {
    assert(instance != NULL);
    assert(!instance->locked);
    free(instance);
}

FuriStatus furi_mutex_acquire(FuriMutex* instance, uint32_t timeout) {
    assert(g_model_lock_depth == 0);
    assert(instance != NULL);
    assert(timeout == FuriWaitForever);
    assert(!instance->locked);
    instance->locked = true;
    return FuriStatusOk;
}

FuriStatus furi_mutex_release(FuriMutex* instance) {
    assert(instance != NULL);
    assert(instance->locked);
    instance->locked = false;
    return FuriStatusOk;
}

// Stubbed HID HAL functions

void hid_hal_mouse_move(Hid* instance, int8_t dx, int8_t dy) {
    assert(instance != NULL);
    HidEvt evt = {.kind = HidEvtMouseMove, .dx = dx, .dy = dy};
    record_event(evt);
}

void hid_hal_mouse_scroll(Hid* instance, int8_t delta) {
    assert(instance != NULL);
    HidEvt evt = {.kind = HidEvtMouseScroll, .delta = delta};
    record_event(evt);
}

void hid_hal_mouse_press(Hid* instance, uint16_t event) {
    assert(instance != NULL);
    HidEvt evt = {.kind = HidEvtMousePress, .code = event};
    record_event(evt);
}

void hid_hal_mouse_release(Hid* instance, uint16_t event) {
    assert(instance != NULL);
    HidEvt evt = {.kind = HidEvtMouseRelease, .code = event};
    record_event(evt);
}

void hid_hal_consumer_key_press(Hid* instance, uint16_t event) {
    assert(instance != NULL);
    HidEvt evt = {.kind = HidEvtConsumerPress, .code = event};
    record_event(evt);
}

void hid_hal_consumer_key_release(Hid* instance, uint16_t event) {
    assert(instance != NULL);
    HidEvt evt = {.kind = HidEvtConsumerRelease, .code = event};
    record_event(evt);
}

void hid_hal_consumer_key_release_all(Hid* instance) {
    assert(instance != NULL);
    HidEvt evt = {.kind = HidEvtConsumerReleaseAll};
    record_event(evt);
}

// Test helpers

static bool send_input(HidTikTok* tiktok, InputKey key, InputType type) {
    View* view = hid_tiktok_get_view(tiktok);
    InputEvent ev = {.key = key, .type = type};
    return view->input_cb(&ev, view->context);
}

static bool fire_timer_once(void) {
    if(!g_active_timer || !g_active_timer->running) {
        return false;
    }
    g_now_ms = g_active_timer->fire_time_ms;
    g_active_timer->running = false;
    g_active_timer->cb(g_active_timer->context);
    return true;
}

static size_t run_timer_until_idle(size_t max_steps) {
    size_t steps = 0;
    while(fire_timer_once()) {
        steps++;
        assert(steps <= max_steps);
    }
    return steps;
}

static void test_cursor_reset_timing(void) {
    Hid fake_hid = {0};
    reset_harness();
    HidTikTok* tiktok = hid_tiktok_alloc(&fake_hid);
    hid_tiktok_set_connected_status(tiktok, true);

    assert(send_input(tiktok, InputKeyUp, InputTypePress) == true);
    assert(g_active_timer->running);
    assert(g_active_timer->delay_ticks == 50);

    size_t steps = run_timer_until_idle(20);
    assert(steps == 10);
    assert(g_now_ms == 453);
    assert(g_event_count == 10);

    for(size_t i = 0; i < 8; i++) {
        assert(g_events[i].kind == HidEvtMouseMove);
        assert(g_events[i].dx == -127 && g_events[i].dy == -127);
        assert(g_events[i].time_ms == i * 50U);
    }
    assert(g_events[8].kind == HidEvtMouseMove);
    assert(g_events[8].dx == 10 && g_events[8].dy == 60);
    assert(g_events[8].time_ms == 400);

    assert(g_events[9].kind == HidEvtMouseMove);
    assert(g_events[9].dx == 0 && g_events[9].dy == 60);
    assert(g_events[9].time_ms == 403);

    // Second press while connected must not re-run cursor reset
    g_event_count = 0;
    assert(send_input(tiktok, InputKeyDown, InputTypePress) == true);
    assert(!g_active_timer->running);
    assert(g_event_count == 0);

    hid_tiktok_free(tiktok);
}

static void test_short_actions_and_no_model_lock(void) {
    Hid fake_hid = {0};
    reset_harness();
    HidTikTok* tiktok = hid_tiktok_alloc(&fake_hid);

    // Double-tap (InputKeyOk short): 25ms -> 75ms -> 25ms
    uint32_t locks_before = g_model_lock_count;
    assert(send_input(tiktok, InputKeyOk, InputTypeShort) == true);
    assert(g_model_lock_count == locks_before);

    size_t steps = run_timer_until_idle(10);
    assert(steps == 3);
    assert(g_now_ms == 125);
    assert(g_event_count == 4);
    assert(
        g_events[0].kind == HidEvtMousePress && g_events[0].code == HID_MOUSE_BTN_LEFT &&
        g_events[0].time_ms == 0);
    assert(
        g_events[1].kind == HidEvtMouseRelease && g_events[1].code == HID_MOUSE_BTN_LEFT &&
        g_events[1].time_ms == 25);
    assert(
        g_events[2].kind == HidEvtMousePress && g_events[2].code == HID_MOUSE_BTN_LEFT &&
        g_events[2].time_ms == 100);
    assert(
        g_events[3].kind == HidEvtMouseRelease && g_events[3].code == HID_MOUSE_BTN_LEFT &&
        g_events[3].time_ms == 125);

    // Pause (InputKeyBack short): 50ms
    reset_harness();
    locks_before = g_model_lock_count;
    assert(send_input(tiktok, InputKeyBack, InputTypeShort) == true);
    assert(g_model_lock_count == locks_before);
    assert(run_timer_until_idle(10) == 1);
    assert(g_now_ms == 50);
    assert(g_event_count == 2);
    assert(
        g_events[0].kind == HidEvtMousePress && g_events[0].code == HID_MOUSE_BTN_LEFT &&
        g_events[0].time_ms == 0);
    assert(
        g_events[1].kind == HidEvtMouseRelease && g_events[1].code == HID_MOUSE_BTN_LEFT &&
        g_events[1].time_ms == 50);

    // Up swipe
    reset_harness();
    locks_before = g_model_lock_count;
    assert(send_input(tiktok, InputKeyUp, InputTypeShort) == true);
    assert(g_model_lock_count == locks_before);
    assert(!g_active_timer->running);
    const int8_t expected_up[5] = {-12, -24, -38, -24, -12};
    assert(g_event_count == 5);
    for(size_t i = 0; i < 5; i++) {
        assert(g_events[i].kind == HidEvtMouseScroll);
        assert(g_events[i].delta == expected_up[i]);
    }

    // Down swipe
    reset_harness();
    locks_before = g_model_lock_count;
    assert(send_input(tiktok, InputKeyDown, InputTypeShort) == true);
    assert(g_model_lock_count == locks_before);
    const int8_t expected_down[5] = {12, 24, 38, 24, 12};
    assert(g_event_count == 5);
    for(size_t i = 0; i < 5; i++) {
        assert(g_events[i].kind == HidEvtMouseScroll);
        assert(g_events[i].delta == expected_down[i]);
    }

    // Consumer keys (Left / Right press & release outside view model lock)
    reset_harness();
    assert(send_input(tiktok, InputKeyLeft, InputTypePress) == true);
    assert(send_input(tiktok, InputKeyLeft, InputTypeRelease) == true);
    assert(send_input(tiktok, InputKeyRight, InputTypePress) == true);
    assert(send_input(tiktok, InputKeyRight, InputTypeRelease) == true);
    assert(g_event_count == 4);
    assert(
        g_events[0].kind == HidEvtConsumerPress &&
        g_events[0].code == HID_CONSUMER_VOLUME_DECREMENT);
    assert(
        g_events[1].kind == HidEvtConsumerRelease &&
        g_events[1].code == HID_CONSUMER_VOLUME_DECREMENT);
    assert(
        g_events[2].kind == HidEvtConsumerPress &&
        g_events[2].code == HID_CONSUMER_VOLUME_INCREMENT);
    assert(
        g_events[3].kind == HidEvtConsumerRelease &&
        g_events[3].code == HID_CONSUMER_VOLUME_INCREMENT);

    hid_tiktok_free(tiktok);
}

static void test_pending_action_after_cursor_reset(void) {
    Hid fake_hid = {0};
    reset_harness();
    HidTikTok* tiktok = hid_tiktok_alloc(&fake_hid);
    hid_tiktok_set_connected_status(tiktok, true);

    // Start cursor reset on first press
    assert(send_input(tiktok, InputKeyOk, InputTypePress) == true);
    assert(fire_timer_once()); // t=50
    assert(fire_timer_once()); // t=100

    // Short OK arrives mid-reset: must queue, not interleave
    assert(send_input(tiktok, InputKeyOk, InputTypeShort) == true);
    assert(g_event_count == 3); // only the 3 corner moves so far

    // Run remaining reset steps + queued double-tap
    size_t steps = run_timer_until_idle(20);
    assert(steps == 8 + 3); // 8 remaining reset timer firings + 3 double-tap firings
    assert(g_now_ms == 453 + 125);
    assert(g_event_count == 10 + 4);

    // Verify all 10 cursor reset moves came strictly before double-tap
    for(size_t i = 0; i < 10; i++) {
        assert(g_events[i].kind == HidEvtMouseMove);
    }
    assert(g_events[10].kind == HidEvtMousePress && g_events[10].time_ms == 453);
    assert(g_events[11].kind == HidEvtMouseRelease && g_events[11].time_ms == 453 + 25);
    assert(g_events[12].kind == HidEvtMousePress && g_events[12].time_ms == 453 + 100);
    assert(g_events[13].kind == HidEvtMouseRelease && g_events[13].time_ms == 453 + 125);

    hid_tiktok_free(tiktok);
}

static void test_cleanup_releases_held_mouse_button(void) {
    Hid fake_hid = {0};

    // 1. View exit mid-click
    reset_harness();
    HidTikTok* tiktok = hid_tiktok_alloc(&fake_hid);
    View* view = hid_tiktok_get_view(tiktok);
    assert(view->exit_cb != NULL);

    assert(send_input(tiktok, InputKeyOk, InputTypeShort) == true);
    assert(g_event_count == 1 && g_events[0].kind == HidEvtMousePress);
    assert(g_active_timer->running);

    view->exit_cb(view->context);
    assert(!g_active_timer->running);
    assert(g_event_count == 2);
    assert(g_events[1].kind == HidEvtMouseRelease && g_events[1].code == HID_MOUSE_BTN_LEFT);

    // 2. BLE disconnect mid-click
    reset_harness();
    hid_tiktok_set_connected_status(tiktok, true);
    assert(send_input(tiktok, InputKeyBack, InputTypeShort) == true);
    assert(g_event_count == 1 && g_events[0].kind == HidEvtMousePress);

    hid_tiktok_set_connected_status(tiktok, false);
    assert(!g_active_timer->running);
    assert(g_event_count == 2);
    assert(g_events[1].kind == HidEvtMouseRelease && g_events[1].code == HID_MOUSE_BTN_LEFT);

    // 3. Long InputKeyBack mid-click
    reset_harness();
    assert(send_input(tiktok, InputKeyOk, InputTypeShort) == true);
    assert(g_event_count == 1 && g_events[0].kind == HidEvtMousePress);

    assert(send_input(tiktok, InputKeyBack, InputTypeLong) == false);
    assert(!g_active_timer->running);
    assert(g_event_count == 3);
    assert(g_events[1].kind == HidEvtMouseRelease && g_events[1].code == HID_MOUSE_BTN_LEFT);
    assert(g_events[2].kind == HidEvtConsumerReleaseAll);

    // 4. hid_tiktok_free mid-click
    reset_harness();
    assert(send_input(tiktok, InputKeyBack, InputTypeShort) == true);
    assert(g_event_count == 1 && g_events[0].kind == HidEvtMousePress);

    hid_tiktok_free(tiktok);
    assert(g_event_count == 2);
    assert(g_events[1].kind == HidEvtMouseRelease && g_events[1].code == HID_MOUSE_BTN_LEFT);
}

int main(void) {
    test_cursor_reset_timing();
    test_short_actions_and_no_model_lock();
    test_pending_action_after_cursor_reset();
    test_cleanup_releases_held_mouse_button();
    printf("All hid_tiktok host tests passed.\n");
    return 0;
}
