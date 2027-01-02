#include <assert.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "subghz_i.h"
#include "views/receiver.h"
#include <dolphin/dolphin.h>
#include <lib/subghz/protocols/bin_raw.h>
#include <toolbox/name_generator.h>

/* ---- Optional allocator wrapping for zero-alloc idle tick checks ---- */
#ifdef WRAP_ALLOCATORS
void* __real_malloc(size_t size);
void* __real_calloc(size_t nmemb, size_t size);
void* __real_realloc(void* ptr, size_t size);
void __real_free(void* ptr);

static size_t g_alloc_calls = 0;

void* __wrap_malloc(size_t size) {
    g_alloc_calls++;
    return __real_malloc(size);
}

void* __wrap_calloc(size_t nmemb, size_t size) {
    g_alloc_calls++;
    return __real_calloc(nmemb, size);
}

void* __wrap_realloc(void* ptr, size_t size) {
    g_alloc_calls++;
    return __real_realloc(ptr, size);
}

void __wrap_free(void* ptr) {
    __real_free(ptr);
}

static void alloc_counter_reset(void) {
    g_alloc_calls = 0;
}
#else
static void alloc_counter_reset(void) {
}
#endif

/* ---- Stubs for icons ---- */
struct Icon {
    int unused;
};

const Icon I_Quest_7x8 = {0};
const Icon I_Static_9x7 = {0};
const Icon I_Dynamic_9x7 = {0};
const Icon I_Raw_9x7 = {0};
const Icon I_Scanning_123x52 = {0};
const Icon I_Fishing_123x52 = {0};
const Icon I_Cos_9x7 = {0};
const Icon I_Lock_7x8 = {0};
const Icon I_Unlock_7x8 = {0};
const Icon I_Sats_6x9 = {0};
const Icon I_sub1_10px = {0};
const Icon I_Pin_back_arrow_10x8 = {0};
const Icon I_WarningDolphin_45x42 = {0};

/* ---- Instrumented View & FuriTimer stubs ---- */
struct View {
    void* model;
    void* context;
    ViewDrawCallback draw_cb;
    ViewInputCallback input_cb;
    ViewCallback enter_cb;
    ViewCallback exit_cb;
    int lock_depth;
    int max_lock_depth;
    size_t commit_total;
    size_t commit_redraws;
    size_t commit_no_redraws;
};

struct FuriTimer {
    FuriTimerCallback cb;
    void* context;
    size_t start_count;
    size_t stop_count;
    uint32_t last_ticks;
};

struct FuriMutex {
    int depth;
};

static View* g_active_view = NULL;
static size_t g_timer_start_total = 0;
static size_t g_timer_start_while_locked = 0;

static void view_counters_reset(View* view) {
    view->max_lock_depth = view->lock_depth;
    view->commit_total = 0;
    view->commit_redraws = 0;
    view->commit_no_redraws = 0;
    g_timer_start_total = 0;
    g_timer_start_while_locked = 0;
}

View* view_alloc(void) {
    View* view = calloc(1, sizeof(View));
    assert(view != NULL);
    g_active_view = view;
    return view;
}

void view_free(View* view) {
    if(g_active_view == view) {
        g_active_view = NULL;
    }
    free(view->model);
    free(view);
}

void view_allocate_model(View* view, ViewModelType type, size_t size) {
    UNUSED(type);
    view->model = calloc(1, size);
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
    if(view->lock_depth > view->max_lock_depth) {
        view->max_lock_depth = view->lock_depth;
    }
    assert(view->lock_depth == 1);
    return view->model;
}

void view_commit_model(View* view, bool update) {
    assert(view != NULL);
    assert(view->lock_depth == 1);
    view->lock_depth--;
    view->commit_total++;
    if(update) {
        view->commit_redraws++;
    } else {
        view->commit_no_redraws++;
    }
}

FuriTimer* furi_timer_alloc(FuriTimerCallback func, FuriTimerType type, void* context) {
    UNUSED(type);
    FuriTimer* timer = calloc(1, sizeof(FuriTimer));
    assert(timer != NULL);
    timer->cb = func;
    timer->context = context;
    return timer;
}

void furi_timer_free(FuriTimer* instance) {
    free(instance);
}

FuriStatus furi_timer_start(FuriTimer* instance, uint32_t ticks) {
    assert(instance != NULL);
    g_timer_start_total++;
    if(g_active_view != NULL && g_active_view->lock_depth > 0) {
        g_timer_start_while_locked++;
    }
    instance->start_count++;
    instance->last_ticks = ticks;
    return FuriStatusOk;
}

FuriStatus furi_timer_stop(FuriTimer* instance) {
    assert(instance != NULL);
    instance->stop_count++;
    return FuriStatusOk;
}

/* Not recursive, as in the scene: taking it twice would hang the app */
FuriStatus furi_mutex_acquire(FuriMutex* instance, uint32_t timeout) {
    assert(instance != NULL);
    assert(timeout == FuriWaitForever);
    assert(instance->depth == 0);
    instance->depth++;
    return FuriStatusOk;
}

FuriStatus furi_mutex_release(FuriMutex* instance) {
    assert(instance != NULL);
    assert(instance->depth == 1);
    instance->depth--;
    return FuriStatusOk;
}

/* ---- Canvas / Elements stubs (needed to link receiver.c) ---- */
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
void canvas_draw_box(Canvas* canvas, int32_t x, int32_t y, size_t w, size_t h) {
    UNUSED(canvas);
    UNUSED(x);
    UNUSED(y);
    UNUSED(w);
    UNUSED(h);
}
void canvas_draw_rbox(Canvas* canvas, int32_t x, int32_t y, size_t w, size_t h, size_t r) {
    UNUSED(canvas);
    UNUSED(x);
    UNUSED(y);
    UNUSED(w);
    UNUSED(h);
    UNUSED(r);
}
void canvas_draw_dot(Canvas* canvas, int32_t x, int32_t y) {
    UNUSED(canvas);
    UNUSED(x);
    UNUSED(y);
}
void canvas_draw_line(Canvas* canvas, int32_t x1, int32_t y1, int32_t x2, int32_t y2) {
    UNUSED(canvas);
    UNUSED(x1);
    UNUSED(y1);
    UNUSED(x2);
    UNUSED(y2);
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
void canvas_draw_icon(Canvas* canvas, int32_t x, int32_t y, const Icon* icon) {
    UNUSED(canvas);
    UNUSED(x);
    UNUSED(y);
    UNUSED(icon);
}
uint16_t canvas_string_width(Canvas* canvas, const char* str) {
    UNUSED(canvas);
    return (uint16_t)(strlen(str) * 5u);
}
size_t canvas_width(const Canvas* canvas) {
    UNUSED(canvas);
    return 128;
}
void elements_button_left(Canvas* canvas, const char* str) {
    UNUSED(canvas);
    UNUSED(str);
}
void elements_string_fit_width(Canvas* canvas, FuriString* string, uint8_t width) {
    UNUSED(canvas);
    UNUSED(string);
    UNUSED(width);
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
void elements_bold_rounded_frame(Canvas* canvas, uint8_t x, uint8_t y, uint8_t w, uint8_t h) {
    UNUSED(canvas);
    UNUSED(x);
    UNUSED(y);
    UNUSED(w);
    UNUSED(h);
}
void elements_multiline_text(Canvas* canvas, uint8_t x, uint8_t y, const char* text) {
    UNUSED(canvas);
    UNUSED(x);
    UNUSED(y);
    UNUSED(text);
}
void subghz_receiver_row_fit(
    Canvas* canvas,
    FuriString* out,
    const char* name,
    uint16_t repeats,
    size_t max_width) {
    UNUSED(canvas);
    UNUSED(repeats);
    UNUSED(max_width);
    furi_string_set_str(out, name);
}

/* ---- Scene stubs (needed to link and exercise subghz_scene_receiver.c) ---- */
const NotificationMessage message_green_255 = {0};
const NotificationMessage message_display_backlight_on = {0};
const NotificationMessage message_display_backlight_off = {0};
const NotificationMessage message_vibro_on = {0};
const NotificationMessage message_vibro_off = {0};
const NotificationMessage message_note_c6 = {0};
const NotificationMessage message_delay_50 = {0};
const NotificationMessage message_delay_500 = {0};
const NotificationMessage message_sound_off = {0};
const NotificationSequence sequence_display_backlight_off = {NULL};
const NotificationSequence sequence_blink_green_10 = {NULL};
const NotificationSequence sequence_blink_red_10 = {NULL};
const NotificationSequence sequence_blink_cyan_10 = {NULL};
const NotificationSequence sequence_blink_magenta_10 = {NULL};
const NotificationSequence sequence_error = {NULL};

static uint32_t g_rtc_timestamp = 0;
static DateTime g_rtc_datetime = {0};
static uint32_t g_txrx_freq = 433920000;
static uint32_t g_hopper_next_freq = 433920000;
static bool g_hopper_should_change = false;
static SubGhzHopperState g_hopper_state = SubGhzHopperStateOFF;
static SubGhzRadioDeviceType g_device_type = SubGhzRadioDeviceTypeInternal;
static size_t g_plugins_skipped = 0;
static float g_radio_rssi = -100.0f;
static uint16_t g_history_items = 0;
static bool g_history_full = false;
static size_t g_free_heap = 65536;
static size_t g_heap_per_item = 0;
static SubGhzReceiverCallback g_rx_callback = NULL;

uint32_t furi_hal_rtc_get_timestamp(void) {
    return g_rtc_timestamp;
}

void furi_hal_rtc_get_datetime(DateTime* datetime) {
    *datetime = g_rtc_datetime;
}

size_t memmgr_get_free_heap(void) {
    return g_free_heap - g_heap_per_item * g_history_items;
}

void* furi_record_open(const char* name) {
    UNUSED(name);
    return NULL;
}

void furi_record_close(const char* name) {
    UNUSED(name);
}

void notification_message(NotificationApp* app, const NotificationSequence* sequence) {
    UNUSED(app);
    UNUSED(sequence);
}

void dolphin_deed(DolphinDeed deed) {
    UNUSED(deed);
}

void view_dispatcher_send_custom_event(ViewDispatcher* view_dispatcher, uint32_t event) {
    UNUSED(view_dispatcher);
    UNUSED(event);
}

void view_dispatcher_switch_to_view(ViewDispatcher* view_dispatcher, uint32_t view_id) {
    UNUSED(view_dispatcher);
    UNUSED(view_id);
}

bool scene_manager_handle_custom_event(SceneManager* scene_manager, uint32_t custom_event) {
    UNUSED(scene_manager);
    UNUSED(custom_event);
    return true;
}

void scene_manager_next_scene(SceneManager* scene_manager, uint32_t next_scene_id) {
    UNUSED(scene_manager);
    UNUSED(next_scene_id);
}

bool scene_manager_search_and_switch_to_previous_scene(
    SceneManager* scene_manager,
    uint32_t scene_id) {
    UNUSED(scene_manager);
    UNUSED(scene_id);
    return true;
}

void scene_manager_set_scene_state(SceneManager* scene_manager, uint32_t scene_id, uint32_t state) {
    UNUSED(scene_manager);
    UNUSED(scene_id);
    UNUSED(state);
}

SubGhzViewReceiver* subghz_get_receiver(SubGhz* subghz) {
    return subghz->subghz_receiver;
}

void subghz_release_lazy_view(SubGhz* subghz, SubGhzViewId view_id) {
    UNUSED(subghz);
    UNUSED(view_id);
}

void subghz_switch_to_view(SubGhz* subghz, SubGhzViewId view_id) {
    view_dispatcher_switch_to_view(subghz->view_dispatcher, view_id);
}

void subghz_txrx_plugins_load(SubGhzTxRx* instance) {
    UNUSED(instance);
}

void subghz_rx_key_state_set(SubGhz* subghz, SubGhzRxKeyState state) {
    subghz->rx_key_state = state;
}

SubGhzRxKeyState subghz_rx_key_state_get(SubGhz* subghz) {
    return subghz->rx_key_state;
}

bool subghz_is_locked(SubGhz* subghz) {
    return subghz->lock == SubGhzLockOn;
}

void subghz_unlock(SubGhz* subghz) {
    subghz->lock = SubGhzLockOff;
}

bool subghz_save_protocol_to_file(
    SubGhz* subghz,
    FlipperFormat* flipper_format,
    const char* dev_file_name) {
    UNUSED(subghz);
    UNUSED(flipper_format);
    UNUSED(dev_file_name);
    return true;
}

void name_generator_make_detailed_datetime(
    char* name,
    size_t max_name_size,
    const char* prefix,
    DateTime* custom_time,
    bool short_name) {
    UNUSED(prefix);
    UNUSED(custom_time);
    UNUSED(short_name);
    snprintf(name, max_name_size, "test");
}

void storage_get_next_filename(
    Storage* storage,
    const char* dirname,
    const char* filename,
    const char* fileextension,
    FuriString* nextfilename,
    uint8_t max_len) {
    UNUSED(storage);
    UNUSED(dirname);
    UNUSED(fileextension);
    UNUSED(max_len);
    furi_string_set_str(nextfilename, filename);
}

bool flipper_format_rewind(FlipperFormat* flipper_format) {
    UNUSED(flipper_format);
    return true;
}

bool flipper_format_read_uint32(
    FlipperFormat* flipper_format,
    const char* key,
    uint32_t* data,
    const uint16_t data_size) {
    UNUSED(flipper_format);
    UNUSED(key);
    UNUSED(data);
    UNUSED(data_size);
    return true;
}

uint32_t subghz_protocol_decoder_base_get_hash_data_long(SubGhzProtocolDecoderBase* decoder_base) {
    UNUSED(decoder_base);
    return 0;
}

static size_t g_bin_raw_free_buffers_calls = 0;

void subghz_protocol_decoder_bin_raw_data_input_rssi(
    SubGhzProtocolDecoderBinRAW* instance,
    float rssi) {
    UNUSED(instance);
    UNUSED(rssi);
}

void subghz_protocol_decoder_bin_raw_free_buffers(SubGhzProtocolDecoderBinRAW* instance) {
    UNUSED(instance);
    g_bin_raw_free_buffers_calls++;
}

void subghz_receiver_reset(SubGhzReceiver* instance) {
    UNUSED(instance);
}

SubGhzThresholdRssiData subghz_threshold_get_rssi_data(SubGhzThresholdRssi* instance, float rssi) {
    UNUSED(instance);
    SubGhzThresholdRssiData data = {.rssi = rssi};
    return data;
}

bool subghz_history_get_text_space_left(
    SubGhzHistory* instance,
    FuriString* output,
    bool ignore_full,
    bool show_sats,
    uint8_t sats) {
    UNUSED(instance);
    if(!ignore_full && g_history_full) {
        if(output) furi_string_set_str(output, "History is FULL");
        return true;
    }
    if(output) {
        if(show_sats) {
            furi_string_printf(output, "%u", (unsigned)sats);
        } else {
            furi_string_printf(output, "%02u", (unsigned)g_history_items);
        }
    }
    return false;
}

uint16_t subghz_history_get_last_index(SubGhzHistory* instance) {
    UNUSED(instance);
    return g_history_items;
}

uint16_t subghz_history_get_item(SubGhzHistory* instance) {
    UNUSED(instance);
    return g_history_items;
}

bool subghz_history_full(SubGhzHistory* instance) {
    UNUSED(instance);
    return g_history_full;
}

void subghz_history_reset(SubGhzHistory* instance) {
    UNUSED(instance);
    g_history_items = 0;
}

void subghz_history_delete_item(SubGhzHistory* instance, uint16_t idx) {
    UNUSED(instance);
    UNUSED(idx);
    if(g_history_items > 0) g_history_items--;
}

bool subghz_history_add_to_history(
    SubGhzHistory* instance,
    void* context,
    SubGhzRadioPreset* preset) {
    UNUSED(instance);
    UNUSED(context);
    UNUSED(preset);
    g_history_items++;
    return true;
}

void subghz_history_get_text_item_menu(SubGhzHistory* instance, FuriString* output, uint16_t idx) {
    UNUSED(instance);
    furi_string_printf(output, "Item %u", (unsigned)idx);
}

void subghz_history_get_time_item_menu(SubGhzHistory* instance, FuriString* output, uint16_t idx) {
    UNUSED(instance);
    furi_string_printf(output, "%u. 12:00:00 ", (unsigned)(idx + 1u));
}

uint8_t subghz_history_get_type_protocol(SubGhzHistory* instance, uint16_t idx) {
    UNUSED(instance);
    UNUSED(idx);
    return SubGhzProtocolTypeStatic;
}

uint16_t subghz_history_get_repeats(SubGhzHistory* instance, uint16_t idx) {
    UNUSED(instance);
    UNUSED(idx);
    return 1;
}

uint32_t subghz_history_get_hash_data(SubGhzHistory* instance, uint16_t idx) {
    UNUSED(instance);
    UNUSED(idx);
    return 0;
}

bool subghz_history_is_protocol(
    SubGhzHistory* instance,
    uint16_t idx,
    const SubGhzProtocol* protocol) {
    UNUSED(instance);
    UNUSED(idx);
    UNUSED(protocol);
    return false;
}

DateTime subghz_history_get_datetime(SubGhzHistory* instance, uint16_t idx) {
    UNUSED(instance);
    UNUSED(idx);
    return g_rtc_datetime;
}

FlipperFormat* subghz_history_get_raw_data(SubGhzHistory* instance, uint16_t idx) {
    UNUSED(instance);
    UNUSED(idx);
    return NULL;
}

SubGhzRadioPreset subghz_txrx_get_preset(SubGhzTxRx* instance) {
    UNUSED(instance);
    SubGhzRadioPreset preset = {0};
    preset.frequency = g_txrx_freq;
    return preset;
}

void subghz_txrx_get_frequency_and_modulation(
    SubGhzTxRx* instance,
    FuriString* frequency,
    FuriString* modulation,
    bool long_name) {
    UNUSED(instance);
    if(frequency) {
        furi_string_printf(
            frequency,
            "%03lu.%02lu",
            (unsigned long)(g_txrx_freq / 1000000u % 1000u),
            (unsigned long)(g_txrx_freq / 10000u % 100u));
    }
    if(modulation) {
        furi_string_set_str(modulation, long_name ? "AM650" : "AM");
    }
}

SubGhzRadioDeviceType subghz_txrx_radio_device_get(SubGhzTxRx* instance) {
    UNUSED(instance);
    return g_device_type;
}

size_t subghz_txrx_plugins_get_skipped_count(SubGhzTxRx* instance) {
    UNUSED(instance);
    return g_plugins_skipped;
}

SubGhzHopperState subghz_txrx_hopper_get_state(SubGhzTxRx* instance) {
    UNUSED(instance);
    return g_hopper_state;
}

void subghz_txrx_hopper_set_state(SubGhzTxRx* instance, SubGhzHopperState state) {
    UNUSED(instance);
    g_hopper_state = state;
}

void subghz_txrx_hopper_update(SubGhzTxRx* instance, float stay_threshold) {
    UNUSED(instance);
    UNUSED(stay_threshold);
    if(g_hopper_should_change) {
        g_txrx_freq = g_hopper_next_freq;
    }
}

void subghz_txrx_hopper_pause(SubGhzTxRx* instance) {
    UNUSED(instance);
    g_hopper_state = SubGhzHopperStatePause;
}

void subghz_txrx_hopper_unpause(SubGhzTxRx* instance) {
    UNUSED(instance);
    g_hopper_state = SubGhzHopperStateRunning;
}

float subghz_txrx_radio_device_get_rssi(SubGhzTxRx* instance) {
    UNUSED(instance);
    return g_radio_rssi;
}

SubGhzProtocolDecoderBase* subghz_txrx_get_decoder(SubGhzTxRx* instance) {
    UNUSED(instance);
    return NULL;
}

bool subghz_txrx_load_decoder_by_name_protocol(SubGhzTxRx* instance, const char* name_protocol) {
    UNUSED(instance);
    UNUSED(name_protocol);
    return true;
}

const char* subghz_txrx_set_preset_internal(
    SubGhzTxRx* instance,
    uint32_t frequency,
    uint8_t index,
    uint8_t tx_power) {
    UNUSED(instance);
    UNUSED(index);
    UNUSED(tx_power);
    g_txrx_freq = frequency;
    return "AM650";
}

void subghz_txrx_set_default_preset(SubGhzTxRx* instance, uint32_t frequency) {
    UNUSED(instance);
    g_txrx_freq = frequency;
}

void subghz_txrx_receiver_set_filter(SubGhzTxRx* instance, SubGhzProtocolFlag filter) {
    UNUSED(instance);
    UNUSED(filter);
}

void subghz_txrx_receiver_set_ignore_filter(
    SubGhzTxRx* instance,
    SubGhzProtocolFilter ignore_filter) {
    UNUSED(instance);
    UNUSED(ignore_filter);
}

void subghz_txrx_set_rx_callback(
    SubGhzTxRx* instance,
    SubGhzReceiverCallback callback,
    void* context) {
    UNUSED(instance);
    UNUSED(context);
    g_rx_callback = callback;
}

void subghz_txrx_speaker_set_state(SubGhzTxRx* instance, SubGhzSpeakerState state) {
    UNUSED(instance);
    UNUSED(state);
}

void subghz_txrx_rx_start(SubGhzTxRx* instance) {
    UNUSED(instance);
}

void subghz_txrx_stop(SubGhzTxRx* instance) {
    UNUSED(instance);
}

SubGhzTxRxStartTxState subghz_txrx_tx_start(SubGhzTxRx* instance, FlipperFormat* flipper_format) {
    UNUSED(instance);
    UNUSED(flipper_format);
    return SubGhzTxRxStartTxStateOk;
}

void dialog_message_show_storage_error(DialogsApp* context, const char* error_text) {
    UNUSED(context);
    UNUSED(error_text);
}

/* ---- Test 1: RSSI redraw gating ---- */
static void test_rssi_gating(void) {
    SubGhzViewReceiver* receiver = subghz_view_receiver_alloc();
    View* view = subghz_view_receiver_get_view(receiver);
    view_counters_reset(view);

    /* Below threshold / NaN when u_rssi starts at 0 -> 0 redraws */
    subghz_receiver_rssi(receiver, -120.0f);
    subghz_receiver_rssi(receiver, -95.0f);
    subghz_receiver_rssi(receiver, -90.0f);
    subghz_receiver_rssi(receiver, NAN);
    assert(view->commit_redraws == 0);
    assert(view->commit_no_redraws == 4);

    /* Rise above threshold: -70.0f - (-90.0f) = 20 -> 1 redraw */
    view_counters_reset(view);
    subghz_receiver_rssi(receiver, -70.0f);
    assert(view->commit_redraws == 1);

    /* Same quantized uint8_t value -> 0 redraws */
    view_counters_reset(view);
    subghz_receiver_rssi(receiver, -70.0f);
    subghz_receiver_rssi(receiver, -69.5f);
    subghz_receiver_rssi(receiver, -69.01f);
    assert(view->commit_redraws == 0);
    assert(view->commit_no_redraws == 3);

    /* Change to 25 -> 1 redraw */
    view_counters_reset(view);
    subghz_receiver_rssi(receiver, -65.0f);
    assert(view->commit_redraws == 1);

    /* Overflow clamp to 255 -> 1 redraw, then repeat -> 0 redraws */
    view_counters_reset(view);
    subghz_receiver_rssi(receiver, 500.0f);
    assert(view->commit_redraws == 1);
    subghz_receiver_rssi(receiver, 999.0f);
    assert(view->commit_redraws == 1);
    assert(view->commit_no_redraws == 1);

    /* Drop back below threshold -> 1 redraw, then repeat -> 0 redraws */
    view_counters_reset(view);
    subghz_receiver_rssi(receiver, -100.0f);
    assert(view->commit_redraws == 1);
    subghz_receiver_rssi(receiver, -100.0f);
    assert(view->commit_redraws == 1);
    assert(view->commit_no_redraws == 1);

    subghz_view_receiver_free(receiver);
}

/* ---- Test 2: Statusbar batching and field-level change gating ---- */
static void test_statusbar_batching_and_gating(void) {
    SubGhzViewReceiver* receiver = subghz_view_receiver_alloc();
    View* view = subghz_view_receiver_get_view(receiver);

    /* Initial update from empty strings / default enums must commit exactly once */
    view_counters_reset(view);
    subghz_view_receiver_update_statusbar(
        receiver,
        "433.92",
        "Int        Mod: AM650",
        "00",
        false,
        false,
        false,
        SubGhzRepeaterStateOff,
        SubGhzRadioDeviceTypeInternal,
        0);
    assert(view->commit_total == 1);
    assert(view->commit_redraws == 1);

    /* Repeated identical calls commit 0 redraws */
    view_counters_reset(view);
    for(int i = 0; i < 10; i++) {
        subghz_view_receiver_update_statusbar(
            receiver,
            "433.92",
            "Int        Mod: AM650",
            "00",
            false,
            false,
            false,
            SubGhzRepeaterStateOff,
            SubGhzRadioDeviceTypeInternal,
            0);
    }
    assert(view->commit_total == 10);
    assert(view->commit_redraws == 0);

    /* Each individual field change triggers exactly 1 redraw */
    view_counters_reset(view);
    subghz_view_receiver_update_statusbar(
        receiver,
        "315.00",
        "Int        Mod: AM650",
        "00",
        false,
        false,
        false,
        SubGhzRepeaterStateOff,
        SubGhzRadioDeviceTypeInternal,
        0);
    assert(view->commit_redraws == 1);

    subghz_view_receiver_update_statusbar(
        receiver,
        "315.00",
        "Ext        Mod: FM476",
        "00",
        false,
        false,
        false,
        SubGhzRepeaterStateOff,
        SubGhzRadioDeviceTypeInternal,
        0);
    assert(view->commit_redraws == 2);

    subghz_view_receiver_update_statusbar(
        receiver,
        "315.00",
        "Ext        Mod: FM476",
        "01",
        false,
        false,
        false,
        SubGhzRepeaterStateOff,
        SubGhzRadioDeviceTypeInternal,
        0);
    assert(view->commit_redraws == 3);

    subghz_view_receiver_update_statusbar(
        receiver,
        "315.00",
        "Ext        Mod: FM476",
        "01",
        true,
        false,
        false,
        SubGhzRepeaterStateOff,
        SubGhzRadioDeviceTypeInternal,
        0);
    assert(view->commit_redraws == 4);

    subghz_view_receiver_update_statusbar(
        receiver,
        "315.00",
        "Ext        Mod: FM476",
        "01",
        true,
        true,
        false,
        SubGhzRepeaterStateOff,
        SubGhzRadioDeviceTypeInternal,
        0);
    assert(view->commit_redraws == 5);

    subghz_view_receiver_update_statusbar(
        receiver,
        "315.00",
        "Ext        Mod: FM476",
        "01",
        true,
        true,
        true,
        SubGhzRepeaterStateOff,
        SubGhzRadioDeviceTypeInternal,
        0);
    assert(view->commit_redraws == 6);

    subghz_view_receiver_update_statusbar(
        receiver,
        "315.00",
        "Ext        Mod: FM476",
        "01",
        true,
        true,
        true,
        SubGhzRepeaterStateOn,
        SubGhzRadioDeviceTypeInternal,
        0);
    assert(view->commit_redraws == 7);

    subghz_view_receiver_update_statusbar(
        receiver,
        "315.00",
        "Ext        Mod: FM476",
        "01",
        true,
        true,
        true,
        SubGhzRepeaterStateOn,
        SubGhzRadioDeviceTypeExternalCC1101,
        0);
    assert(view->commit_redraws == 8);

    subghz_view_receiver_update_statusbar(
        receiver,
        "315.00",
        "Ext        Mod: FM476",
        "01",
        true,
        true,
        true,
        SubGhzRepeaterStateOn,
        SubGhzRadioDeviceTypeExternalCC1101,
        2);
    assert(view->commit_redraws == 9);

    /* Legacy compatibility setters (used by decode_raw) also gate unchanged values */
    view_counters_reset(view);
    subghz_view_receiver_add_data_statusbar(
        receiver, "315.00", "Ext        Mod: FM476", "01", true, true, true, SubGhzRepeaterStateOn);
    subghz_view_receiver_set_radio_device_type(receiver, SubGhzRadioDeviceTypeExternalCC1101);
    subghz_view_receiver_set_plugins_skipped(receiver, 2);
    assert(view->commit_redraws == 0);

    subghz_view_receiver_add_data_statusbar(
        receiver, "868.35", "Ext        Mod: FM476", "01", true, true, true, SubGhzRepeaterStateOn);
    subghz_view_receiver_set_radio_device_type(receiver, SubGhzRadioDeviceTypeInternal);
    subghz_view_receiver_set_plugins_skipped(receiver, 3);
    assert(view->commit_redraws == 3);

    /* After exit, re-applying initial values must still commit a redraw */
    subghz_view_receiver_exit(receiver);
    view_counters_reset(view);
    subghz_view_receiver_update_statusbar(
        receiver,
        "433.92",
        "Int        Mod: AM650",
        "00",
        false,
        false,
        false,
        SubGhzRepeaterStateOff,
        SubGhzRadioDeviceTypeInternal,
        0);
    assert(view->commit_redraws == 1);

    subghz_view_receiver_free(receiver);
}

/* ---- Test 3: Flattened subghz_view_receiver_add_item_to_menu ---- */
static void test_add_item_to_menu_flattened(void) {
    SubGhzViewReceiver* receiver = subghz_view_receiver_alloc();
    View* view = subghz_view_receiver_get_view(receiver);

    /* 1st item: idx stays 0, timer not started, exactly 1 commit, no nested lock */
    view_counters_reset(view);
    subghz_view_receiver_add_item_to_menu(
        receiver, "Sig 1", "1. 12:00:01 ", SubGhzProtocolTypeStatic, 1);
    assert(view->commit_total == 1);
    assert(view->commit_redraws == 1);
    assert(view->max_lock_depth == 1);
    assert(g_timer_start_total == 0);
    assert(g_timer_start_while_locked == 0);
    assert(subghz_view_receiver_get_idx_menu(receiver) == 0);

    /* Items 2..6: each commits once, no nested lock, timer starts AFTER lock release */
    for(uint16_t i = 2; i <= 6; i++) {
        char name[16];
        char time_str[24];
        snprintf(name, sizeof(name), "Sig %u", (unsigned)i);
        snprintf(time_str, sizeof(time_str), "%u. 12:00:0%u ", (unsigned)i, (unsigned)i);
        view_counters_reset(view);
        subghz_view_receiver_add_item_to_menu(
            receiver, name, time_str, SubGhzProtocolTypeDynamic, i);
        assert(view->commit_total == 1);
        assert(view->commit_redraws == 1);
        assert(view->max_lock_depth == 1);
        assert(g_timer_start_total == 1);
        assert(g_timer_start_while_locked == 0);
        assert(subghz_view_receiver_get_idx_menu(receiver) == (uint16_t)(i - 1u));
    }

    /* When user is not at the tail item, adding an item commits once and does not start timer */
    subghz_view_receiver_set_idx_menu(receiver, 1);
    view_counters_reset(view);
    subghz_view_receiver_add_item_to_menu(
        receiver, "Sig 7", "7. 12:00:07 ", SubGhzProtocolTypeStatic, 1);
    assert(view->commit_total == 1);
    assert(view->commit_redraws == 1);
    assert(view->max_lock_depth == 1);
    assert(g_timer_start_total == 0);
    assert(subghz_view_receiver_get_idx_menu(receiver) == 1);

    subghz_view_receiver_free(receiver);
}

/* ---- Test 4: Scene-level idle ticks with hopping and GPS ---- */
static void test_scene_receiver_idle_ticks(void) {
    FuriMutex mutex = {0};
    SubGhz subghz = {.history_mutex = &mutex};
    SubGhzLastSettings settings = {0};
    SubGhzGPS gps = {0};
    subghz.last_settings = &settings;
    subghz.subghz_receiver = subghz_view_receiver_alloc();
    subghz.rx_key_state = SubGhzRxKeyStateIDLE;
    settings.frequency = 433920000;
    settings.enable_hopping = true;
    settings.hopping_threshold = -90.0f;

    g_txrx_freq = 433920000;
    g_hopper_next_freq = 433920000;
    g_hopper_should_change = false;
    g_hopper_state = SubGhzHopperStateRunning;
    g_device_type = SubGhzRadioDeviceTypeInternal;
    g_plugins_skipped = 0;
    g_radio_rssi = -100.0f;
    g_history_items = 0;
    g_history_full = false;
    g_rtc_timestamp = 100; /* even -> show_sats = false */
    g_rtc_datetime.second = 10;
    gps.fix_second = 10;
    gps.satellites = 7;
    subghz.gps = &gps;

    View* view = subghz_view_receiver_get_view(subghz.subghz_receiver);
    /* BinRAW off by default -> on_enter frees BinRAW capture buffers */
    g_bin_raw_free_buffers_calls = 0;
    subghz.filter = SubGhzProtocolFlag_Decodable;
    subghz_scene_receiver_on_enter(&subghz);
    assert(g_bin_raw_free_buffers_calls == 1);

    /* BinRAW on -> on_enter leaves BinRAW capture buffers intact */
    g_bin_raw_free_buffers_calls = 0;
    subghz.filter = SubGhzProtocolFlag_Decodable | SubGhzProtocolFlag_BinRAW;
    subghz_scene_receiver_on_enter(&subghz);
    assert(g_bin_raw_free_buffers_calls == 0);

    /* Restore BinRAW off for the idle tick tests */
    subghz.filter = SubGhzProtocolFlag_Decodable;

    SceneManagerEvent tick = {.type = SceneManagerEventTypeTick, .event = 0};

    /* 1. Idle 10 ticks (1 second): hopper stays on freq, GPS same second, RSSI unchanged -> 0 redraws, 0 allocs */
    view_counters_reset(view);
    alloc_counter_reset();
    for(int i = 0; i < 10; i++) {
        subghz_scene_receiver_on_event(&subghz, tick);
    }
    assert(view->commit_redraws == 0);
#ifdef WRAP_ALLOCATORS
    assert(g_alloc_calls == 0);
#endif

    /* 2. Both hopper frequency AND GPS show_sats change on the SAME tick -> exactly 1 redraw! */
    view_counters_reset(view);
    g_hopper_should_change = true;
    g_hopper_next_freq = 315000000;
    g_rtc_timestamp = 101; /* odd -> show_sats flips false -> true */
    subghz_scene_receiver_on_event(&subghz, tick);
    assert(view->commit_redraws == 1);

    /* 3. Subsequent 9 ticks in the same second with unchanged frequency -> 0 redraws, 0 allocs */
    g_hopper_should_change = false;
    view_counters_reset(view);
    alloc_counter_reset();
    for(int i = 0; i < 9; i++) {
        subghz_scene_receiver_on_event(&subghz, tick);
    }
    assert(view->commit_redraws == 0);
#ifdef WRAP_ALLOCATORS
    assert(g_alloc_calls == 0);
#endif

    /* 4. GPS fix expires (> 15s) while show_sats is true -> satellites 7 -> 0 -> 1 redraw */
    view_counters_reset(view);
    g_rtc_datetime.second = 30;
    subghz_scene_receiver_on_event(&subghz, tick);
    assert(gps.satellites == 0);
    assert(view->commit_redraws == 1);

    /* 5. Next tick in same second after timeout -> 0 redraws, 0 allocs */
    view_counters_reset(view);
    alloc_counter_reset();
    subghz_scene_receiver_on_event(&subghz, tick);
    assert(view->commit_redraws == 0);
#ifdef WRAP_ALLOCATORS
    assert(g_alloc_calls == 0);
#endif

    /* 6. Next second: show_sats flips true -> false -> 1 redraw */
    view_counters_reset(view);
    g_rtc_timestamp = 102;
    subghz_scene_receiver_on_event(&subghz, tick);
    assert(view->commit_redraws == 1);

    /* Clean up repeater timer allocated by on_enter */
    if(subghz.timer) {
        furi_timer_free(subghz.timer);
    }
    subghz_view_receiver_free(subghz.subghz_receiver);
}

/* ---- Test 5: Signals that come while another scene is open and the list is freed ---- */
static void test_scene_receiver_list_away(void) {
    FuriMutex mutex = {0};
    SubGhz subghz = {.history_mutex = &mutex};
    SubGhzLastSettings settings = {.frequency = 433920000, .delete_old_signals = true};
    SubGhzProtocol protocol = {.name = "Test", .type = SubGhzProtocolTypeStatic};
    SubGhzProtocolDecoderBase decoder = {.protocol = &protocol};
    subghz.last_settings = &settings;
    subghz.subghz_receiver = subghz_view_receiver_alloc();
    subghz.rx_key_state = SubGhzRxKeyStateIDLE;
    g_history_items = 0;
    g_history_full = false;
    g_rx_callback = NULL;

    subghz_scene_receiver_on_enter(&subghz);
    assert(subghz.receiver_list_shown);
    assert(g_rx_callback != NULL);
    for(int i = 0; i < 3; i++) {
        g_rx_callback(NULL, &decoder, &subghz);
    }
    assert(g_history_items == 3);
    subghz_view_receiver_set_idx_menu(subghz.subghz_receiver, 2);
    assert(subghz_view_receiver_get_idx_menu(subghz.subghz_receiver) == 2);
    subghz.idx_menu_chosen = 2;

    /* The app frees the list view on the way out, so any use of it crashes here */
    subghz_scene_receiver_on_exit(&subghz);
    assert(!subghz.receiver_list_shown);
    subghz_view_receiver_free(subghz.subghz_receiver);
    subghz.subghz_receiver = NULL;
    subghz.remove_duplicates = true;
    for(int i = 0; i < 2; i++) {
        g_rx_callback(NULL, &decoder, &subghz);
    }
    assert(mutex.depth == 0);
    assert(g_history_items == 5);
    assert(subghz.idx_menu_chosen == 2);

    /* Short of memory: the oldest signals go until the list fits again too, and
       the chosen one stays chosen. 5 left need 8 KB + 640 + 144 * 6 = 9696. */
    g_history_items = 10;
    subghz.idx_menu_chosen = 7;
    g_heap_per_item = 1024;
    g_free_heap = 9696 + 5 * 1024;
    g_rx_callback(NULL, &decoder, &subghz);
    assert(g_history_items == 6);
    assert(subghz.idx_menu_chosen == 2);

    /* Without deleting old ones a signal that has no room is not added */
    settings.delete_old_signals = false;
    g_rx_callback(NULL, &decoder, &subghz);
    assert(g_history_items == 6);
    assert(mutex.depth == 0);

    /* Back in Read: the list is made from the history again */
    g_heap_per_item = 0;
    g_free_heap = 65536;
    subghz.subghz_receiver = subghz_view_receiver_alloc();
    subghz_scene_receiver_on_enter(&subghz);
    assert(subghz.receiver_list_shown);
    assert(subghz_view_receiver_get_idx_menu(subghz.subghz_receiver) == 2);
    subghz_view_receiver_set_idx_menu(subghz.subghz_receiver, 5);
    assert(subghz_view_receiver_get_idx_menu(subghz.subghz_receiver) == 5);

    furi_timer_free(subghz.timer);
    subghz_view_receiver_free(subghz.subghz_receiver);
}

int main(void) {
    test_rssi_gating();
    test_statusbar_batching_and_gating();
    test_add_item_to_menu_flattened();
    test_scene_receiver_idle_ticks();
    test_scene_receiver_list_away();

#ifdef WRAP_ALLOCATORS
    printf("subghz_receiver_view host tests passed (wrap + zero-alloc verified)\n");
#else
    printf("subghz_receiver_view host tests passed (ASan + UBSan verified)\n");
#endif
    return 0;
}
