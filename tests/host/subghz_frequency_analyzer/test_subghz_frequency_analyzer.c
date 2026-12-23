#include <assert.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "subghz_i.h"
#include "views/subghz_frequency_analyzer.h"
#include "helpers/subghz_frequency_analyzer_worker.h"
#include <lib/drivers/cc1101.h>
#include <float_tools.h>

/* ---- External non-static functions from subghz_frequency_analyzer.c ---- */
extern void subghz_frequency_analyzer_pair_callback(
    void* context,
    uint32_t frequency,
    float rssi,
    bool signal);

/* ---- Mirror of SubGhzFrequencyAnalyzerModel for verification ---- */
#define TEST_MAX_HISTORY 4
typedef struct {
    uint32_t frequency;
    uint32_t frequency_to_save;
    float rssi;
    uint32_t history_frequency[TEST_MAX_HISTORY];
    uint8_t history_frequency_rx_count[TEST_MAX_HISTORY];
    bool signal;
    float rssi_last;
    float trigger;
    SubGHzFrequencyAnalyzerFeedbackLevel feedback_level;
    uint8_t selected_index;
    uint8_t max_index;
    bool show_frame;
    bool is_ext_radio;
} TestFrequencyAnalyzerModel;

/* ---- Icon stubs ---- */
struct Icon {
    int unused;
};

const Icon I_MHz_25x11 = {0};
const Icon I_Volup_8x6 = {0};
const Icon I_Voldwn_6x6 = {0};

/* ---- Instrumented View stub ---- */
struct View {
    void* model;
    size_t model_size;
    void* context;
    ViewDrawCallback draw_cb;
    ViewInputCallback input_cb;
    ViewCallback enter_cb;
    ViewCallback exit_cb;
    int lock_depth;
    int max_lock_depth;
    size_t lock_count;
    size_t commit_total;
    size_t commit_redraws;
    size_t commit_no_redraws;
};

static View* g_view = NULL;

static void view_counters_reset(View* view) {
    view->max_lock_depth = view->lock_depth;
    view->lock_count = 0;
    view->commit_total = 0;
    view->commit_redraws = 0;
    view->commit_no_redraws = 0;
}

View* view_alloc(void) {
    View* view = calloc(1, sizeof(View));
    assert(view != NULL);
    g_view = view;
    return view;
}

void view_free(View* view) {
    if(g_view == view) {
        g_view = NULL;
    }
    free(view->model);
    free(view);
}

void view_allocate_model(View* view, ViewModelType type, size_t size) {
    UNUSED(type);
    assert(size == sizeof(TestFrequencyAnalyzerModel));
    view->model = calloc(1, size);
    view->model_size = size;
    assert(view->model != NULL);
}

void view_set_context(View* view, void* context) {
    view->context = context;
}

void view_set_draw_callback(View* view, ViewDrawCallback callback) {
    view->draw_cb = callback;
}

void view_set_input_callback(View* view, ViewInputCallback callback) {
    view->input_cb = callback;
}

void view_set_enter_callback(View* view, ViewCallback callback) {
    view->enter_cb = callback;
}

void view_set_exit_callback(View* view, ViewCallback callback) {
    view->exit_cb = callback;
}

void* view_get_model(View* view) {
    assert(view != NULL);
    view->lock_depth++;
    view->lock_count++;
    if(view->lock_depth > view->max_lock_depth) {
        view->max_lock_depth = view->lock_depth;
    }
    return view->model;
}

void view_commit_model(View* view, bool update) {
    assert(view != NULL);
    assert(view->lock_depth > 0);
    view->lock_depth--;
    view->commit_total++;
    if(update) {
        view->commit_redraws++;
    } else {
        view->commit_no_redraws++;
    }
}

/* ---- Canvas / elements / record stubs ---- */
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
void canvas_draw_box(Canvas* canvas, int32_t x, int32_t y, size_t width, size_t height) {
    UNUSED(canvas);
    UNUSED(x);
    UNUSED(y);
    UNUSED(width);
    UNUSED(height);
}
void canvas_draw_line(Canvas* canvas, int32_t x1, int32_t y1, int32_t x2, int32_t y2) {
    UNUSED(canvas);
    UNUSED(x1);
    UNUSED(y1);
    UNUSED(x2);
    UNUSED(y2);
}
void canvas_draw_dot(Canvas* canvas, int32_t x, int32_t y) {
    UNUSED(canvas);
    UNUSED(x);
    UNUSED(y);
}
void canvas_draw_icon(Canvas* canvas, int32_t x, int32_t y, const Icon* icon) {
    UNUSED(canvas);
    UNUSED(x);
    UNUSED(y);
    UNUSED(icon);
}
void elements_frame(Canvas* canvas, int32_t x, int32_t y, size_t width, size_t height) {
    UNUSED(canvas);
    UNUSED(x);
    UNUSED(y);
    UNUSED(width);
    UNUSED(height);
}
void elements_button_left(Canvas* canvas, const char* str) {
    UNUSED(canvas);
    UNUSED(str);
}
void elements_button_right(Canvas* canvas, const char* str) {
    UNUSED(canvas);
    UNUSED(str);
}
void* furi_record_open(const char* name) {
    UNUSED(name);
    return NULL;
}
void furi_record_close(const char* name) {
    UNUSED(name);
}

/* ---- SubGhzTxRx & SubGhzSetting stubs ---- */
struct SubGhzSetting {
    const uint32_t* freqs;
    size_t count;
};

static const uint32_t g_test_freqs[] = {
    315000000,
    433920000,
    868350000,
};

static SubGhzSetting g_test_setting = {
    .freqs = g_test_freqs,
    .count = sizeof(g_test_freqs) / sizeof(g_test_freqs[0]),
};

SubGhzSetting* subghz_txrx_get_setting(SubGhzTxRx* instance) {
    UNUSED(instance);
    return &g_test_setting;
}

SubGhzRadioDeviceType subghz_txrx_radio_device_get(SubGhzTxRx* instance) {
    UNUSED(instance);
    return SubGhzRadioDeviceTypeInternal;
}

bool subghz_txrx_radio_device_is_frequency_valid(SubGhzTxRx* instance, uint32_t frequency) {
    UNUSED(instance);
    return frequency >= 300000000 && frequency <= 928000000;
}

size_t subghz_setting_get_frequency_count(SubGhzSetting* instance) {
    return instance->count;
}

uint32_t subghz_setting_get_frequency(SubGhzSetting* instance, size_t idx) {
    assert(idx < instance->count);
    return instance->freqs[idx];
}

/* ---- CC1101 / SPI / SubGhz HAL stubs ---- */
const FuriHalSpiBusHandle furi_hal_spi_bus_handle_subghz = {0};

static uint32_t g_current_freq = 0;
static uint32_t g_signal_freq = 0;
static float g_signal_rssi = -120.0f;
static float g_noise_rssi = -120.0f;
static bool g_signal_active = false;

void furi_hal_spi_acquire(const FuriHalSpiBusHandle* handle) {
    UNUSED(handle);
}
void furi_hal_spi_release(const FuriHalSpiBusHandle* handle) {
    UNUSED(handle);
}
void furi_hal_subghz_reset(void) {
}
void furi_hal_subghz_idle(void) {
}
void furi_hal_subghz_sleep(void) {
}
void furi_hal_subghz_set_path(FuriHalSubGhzPath path) {
    UNUSED(path);
}
bool furi_hal_subghz_is_frequency_valid(uint32_t value) {
    return value >= 300000000 && value <= 928000000;
}
float furi_hal_subghz_get_rssi(void) {
    if(g_signal_active && g_current_freq == g_signal_freq) {
        return g_signal_rssi;
    }
    return g_noise_rssi;
}

CC1101Status cc1101_flush_rx(const FuriHalSpiBusHandle* handle) {
    UNUSED(handle);
    CC1101Status s = {0};
    return s;
}
CC1101Status cc1101_flush_tx(const FuriHalSpiBusHandle* handle) {
    UNUSED(handle);
    CC1101Status s = {0};
    return s;
}
CC1101Status cc1101_write_reg(const FuriHalSpiBusHandle* handle, uint8_t reg, uint8_t data) {
    UNUSED(handle);
    UNUSED(reg);
    UNUSED(data);
    CC1101Status s = {0};
    return s;
}
CC1101Status cc1101_switch_to_idle(const FuriHalSpiBusHandle* handle) {
    UNUSED(handle);
    CC1101Status s = {0};
    return s;
}
CC1101Status cc1101_switch_to_rx(const FuriHalSpiBusHandle* handle) {
    UNUSED(handle);
    CC1101Status s = {0};
    return s;
}
CC1101Status cc1101_calibrate(const FuriHalSpiBusHandle* handle) {
    UNUSED(handle);
    CC1101Status s = {0};
    return s;
}
bool cc1101_wait_status_state(
    const FuriHalSpiBusHandle* handle,
    CC1101State state,
    uint32_t timeout_us) {
    UNUSED(handle);
    UNUSED(state);
    UNUSED(timeout_us);
    return true;
}
uint32_t cc1101_set_frequency(const FuriHalSpiBusHandle* handle, uint32_t value) {
    UNUSED(handle);
    g_current_freq = value;
    return value;
}

/* ---- Deterministic FuriThread stub ---- */
struct FuriThread {
    FuriThreadCallback callback;
    void* context;
    bool started;
    bool joined;
};

static FuriThread* g_worker_thread = NULL;
static bool g_enter_saw_model_initialized_before_start = false;
static float g_saved_trigger_level = -78.0f;

typedef void (*PassHook)(size_t pass_index);
static PassHook g_pass_hook = NULL;
static size_t g_pass_index = 0;

FuriThread* furi_thread_alloc_ex(
    const char* name,
    uint32_t stack_size,
    FuriThreadCallback callback,
    void* context) {
    UNUSED(name);
    UNUSED(stack_size);
    FuriThread* thread = calloc(1, sizeof(FuriThread));
    assert(thread != NULL);
    thread->callback = callback;
    thread->context = context;
    g_worker_thread = thread;
    return thread;
}

void furi_thread_free(FuriThread* thread) {
    if(g_worker_thread == thread) {
        g_worker_thread = NULL;
    }
    free(thread);
}

void furi_thread_start(FuriThread* thread) {
    assert(thread != NULL);
    thread->started = true;
    /* Verify enter() initialized the view model BEFORE starting the worker thread. */
    if(g_view && g_view->model) {
        TestFrequencyAnalyzerModel* model = g_view->model;
        if(float_is_equal(model->trigger, g_saved_trigger_level) && !model->signal &&
           g_view->commit_redraws == 1) {
            g_enter_saw_model_initialized_before_start = true;
        }
    }
}

bool furi_thread_join(FuriThread* thread) {
    assert(thread != NULL);
    thread->joined = true;
    return true;
}

void furi_delay_ms(uint32_t milliseconds) {
    /* Top-of-loop delay in worker thread is 10 ms; per-step RX delay is 2 ms. */
    if(milliseconds == 10) {
        if(g_pass_hook) {
            g_pass_hook(g_pass_index);
        }
        g_pass_index++;
    }
}

/* ---- Event tracking callback ---- */
static size_t g_lock_events = 0;
static size_t g_unlock_events = 0;
static size_t g_callbacks_while_locked = 0;

static void test_analyzer_callback(SubGhzCustomEvent event, void* context) {
    UNUSED(context);
    if(g_view && g_view->lock_depth > 0) {
        g_callbacks_while_locked++;
    }
    if(event == SubGhzCustomEventSceneAnalyzerLock) {
        g_lock_events++;
    } else if(event == SubGhzCustomEventSceneAnalyzerUnlock) {
        g_unlock_events++;
    }
}

static void events_reset(void) {
    g_lock_events = 0;
    g_unlock_events = 0;
    g_callbacks_while_locked = 0;
}

/* ---- Scripted worker scan pass driver ---- */
static SubGhzFrequencyAnalyzerWorker* g_active_worker = NULL;

static size_t g_idle_before_lock_redraws = 0;
static size_t g_idle_before_lock_locks = 0;
static size_t g_lock_redraws = 0;
static size_t g_lock_events_after_lock = 0;
static size_t g_hold_release_redraws = 0;
static bool g_hold_release_signal_cleared = false;
static uint32_t g_hold_release_frequency = 0;
static size_t g_hold_wait_redraws = 0;
static size_t g_unlock_redraws = 0;
static size_t g_unlock_locks = 0;
static size_t g_unlock_events_after_unlock = 0;
static size_t g_idle_after_unlock_redraws = 0;
static size_t g_idle_after_unlock_locks = 0;

/*
 * Pass schedule:
 *   0..19  : 20 idle passes (no signal) -> expect 0 redraws, 0 model locks
 *   20     : signal active at 433.92 MHz, -70.0 dBm -> expect 1 lock event, 1 redraw
 *   21     : signal drops (sample_hold_counter 20 -> 19) -> expect 0 redraws
 *   22     : signal drops (sample_hold_counter 19 -> 18) -> expect 1 redraw (signal=false)
 *   23..40 : signal drops (sample_hold_counter 18 -> 0)  -> expect 0 redraws
 *   41     : sample_hold_counter == 0, !idle_reported -> expect 1 unlock event, 1 redraw, 1 lock!
 *   42..61 : 20 idle passes after unlock -> expect 0 redraws, 0 model locks
 *   62     : stop worker
 */
static void scripted_lifecycle_hook(size_t pass) {
    TestFrequencyAnalyzerModel* model = g_view->model;

    if(pass == 0) {
        g_signal_active = false;
        view_counters_reset(g_view);
        events_reset();
    } else if(pass == 20) {
        g_idle_before_lock_redraws = g_view->commit_redraws;
        g_idle_before_lock_locks = g_view->lock_count;

        view_counters_reset(g_view);
        events_reset();
        g_signal_active = true;
        g_signal_freq = 433920000;
        g_signal_rssi = -70.0f;
    } else if(pass == 21) {
        g_lock_redraws = g_view->commit_redraws;
        g_lock_events_after_lock = g_lock_events;

        view_counters_reset(g_view);
        events_reset();
        g_signal_active = false;
    } else if(pass == 23) {
        g_hold_release_redraws = g_view->commit_redraws;
        g_hold_release_signal_cleared = !model->signal;
        g_hold_release_frequency = model->frequency;

        view_counters_reset(g_view);
        events_reset();
    } else if(pass == 41) {
        g_hold_wait_redraws = g_view->commit_redraws;

        view_counters_reset(g_view);
        events_reset();
    } else if(pass == 42) {
        g_unlock_redraws = g_view->commit_redraws;
        g_unlock_locks = g_view->lock_count;
        g_unlock_events_after_unlock = g_unlock_events;

        view_counters_reset(g_view);
        events_reset();
    } else if(pass == 62) {
        g_idle_after_unlock_redraws = g_view->commit_redraws;
        g_idle_after_unlock_locks = g_view->lock_count;
        subghz_frequency_analyzer_worker_stop(g_active_worker);
    }
}

static void test_enter_and_worker_lifecycle(void) {
    SubGhzLastSettings last_settings = {0};
    last_settings.frequency_analyzer_trigger = g_saved_trigger_level;

    SubGhz subghz = {0};
    subghz.last_settings = &last_settings;

    SubGhzFrequencyAnalyzer* analyzer = subghz_frequency_analyzer_alloc(NULL);
    assert(analyzer != NULL);
    subghz_frequency_analyzer_set_callback(analyzer, test_analyzer_callback, &subghz);

    g_enter_saw_model_initialized_before_start = false;
    g_view->enter_cb(analyzer);

    /* 1. Verify enter() initialized model->trigger, model->signal, and committed before worker start. */
    assert(g_enter_saw_model_initialized_before_start);
    TestFrequencyAnalyzerModel* model = g_view->model;
    assert(float_is_equal(model->trigger, g_saved_trigger_level));
    assert(!model->signal);
    assert(model->frequency == 0);
    assert(float_is_equal(model->rssi, 0.f));

    /* 2. Drive the real worker thread deterministically through idle -> lock -> hold -> unlock -> idle. */
    assert(g_worker_thread != NULL);
    g_active_worker = g_worker_thread->context;
    g_pass_index = 0;
    g_pass_hook = scripted_lifecycle_hook;
    g_worker_thread->callback(g_worker_thread->context);
    g_pass_hook = NULL;

    /* Idle before lock: 0 redraws, 0 model mutex locks across 20 scan passes. */
    assert(g_idle_before_lock_redraws == 0);
    assert(g_idle_before_lock_locks == 0);

    /* Lock: 1 redraw, 1 lock event, no callback while mutex held. */
    assert(g_lock_redraws == 1);
    assert(g_lock_events_after_lock == 1);

    /* Hold release at sample_hold_counter == 18: 1 redraw clearing signal highlight, frequency kept. */
    assert(g_hold_release_redraws == 1);
    assert(g_hold_release_signal_cleared);
    assert(g_hold_release_frequency == 433920000);

    /* Remaining hold ticks (18 -> 0): 0 redraws. */
    assert(g_hold_wait_redraws == 0);

    /* Unlock: 1 unlock event, 1 redraw, and ONLY 1 view model mutex acquisition (coalesced). */
    assert(g_unlock_events_after_unlock == 1);
    assert(g_unlock_redraws == 1);
    assert(g_unlock_locks == 1);
    assert(model->history_frequency[0] == 433920000);
    assert(model->history_frequency_rx_count[0] == 0);
    assert(model->max_index == 1);
    assert(model->show_frame);
    assert(model->frequency == 0);
    assert(float_is_equal(model->rssi, 0.f));

    /* Idle after unlock: 0 redraws, 0 model mutex locks across 20 scan passes. */
    assert(g_idle_after_unlock_redraws == 0);
    assert(g_idle_after_unlock_locks == 0);

    /* Callbacks must NEVER run while holding the view model mutex. */
    assert(g_callbacks_while_locked == 0);

    /* 3. Verify direct repeated idle pair_callback calls do not commit redraws. */
    view_counters_reset(g_view);
    for(int i = 0; i < 10; i++) {
        subghz_frequency_analyzer_pair_callback(analyzer, 0, 0.f, false);
    }
    assert(g_view->commit_redraws == 0);
    assert(g_view->commit_no_redraws == 10);

    /* 4. Verify Left/Right trigger key presses update model->trigger and commit redraws. */
    view_counters_reset(g_view);
    InputEvent right_event = {.type = InputTypePress, .key = InputKeyRight};
    assert(g_view->input_cb(&right_event, analyzer));
    assert(g_view->commit_redraws == 1);
    assert(float_is_equal(model->trigger, g_saved_trigger_level + 1.0f));

    view_counters_reset(g_view);
    InputEvent left_event = {.type = InputTypePress, .key = InputKeyLeft};
    assert(g_view->input_cb(&left_event, analyzer));
    assert(g_view->commit_redraws == 1);
    assert(float_is_equal(model->trigger, g_saved_trigger_level));

    /* 5. Verify history ordering, frequency rounding, and rx_count increment across multiple locks/unlocks. */
    /* Lock on 315.000120 MHz -> rounded to 315000000 Hz, then unlock. */
    view_counters_reset(g_view);
    events_reset();
    subghz_frequency_analyzer_pair_callback(analyzer, 315000120, -72.0f, true);
    assert(g_lock_events == 1);
    assert(g_view->commit_redraws == 1);
    assert(model->frequency == 315000000);

    view_counters_reset(g_view);
    events_reset();
    subghz_frequency_analyzer_pair_callback(analyzer, 0, 0.f, false);
    assert(g_unlock_events == 1);
    assert(g_view->commit_redraws == 1);
    assert(g_view->lock_count == 1);
    assert(model->history_frequency[0] == 315000000);
    assert(model->history_frequency[1] == 433920000);
    assert(model->max_index == 2);

    /* Lock on 433.92 MHz again and unlock -> moves to index 0 with rx_count == 2. */
    subghz_frequency_analyzer_pair_callback(analyzer, 433920000, -68.0f, true);
    view_counters_reset(g_view);
    events_reset();
    subghz_frequency_analyzer_pair_callback(analyzer, 0, 0.f, false);
    assert(g_unlock_events == 1);
    assert(g_view->commit_redraws == 1);
    assert(g_view->lock_count == 1);
    assert(model->history_frequency[0] == 433920000);
    assert(model->history_frequency_rx_count[0] == 2);
    assert(model->history_frequency[1] == 315000000);
    assert(model->max_index == 2);
    assert(g_callbacks_while_locked == 0);

    g_view->exit_cb(analyzer);
    subghz_frequency_analyzer_free(analyzer);
}

int main(void) {
    test_enter_and_worker_lifecycle();
    printf("subghz_frequency_analyzer: all tests passed\n");
    return 0;
}
