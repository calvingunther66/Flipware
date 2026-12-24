#include "../lfrfid_i.h"
#include "../t5577_sniffer.h"
#include "../t5577_password_dict.h"
#include <furi_hal_rfid.h>

#define T5577_SNIFF_RING_SIZE  256U
#define T5577_SNIFF_RING_MASK  (T5577_SNIFF_RING_SIZE - 1U)
#define T5577_SNIFF_POLL_MS    5U
#define T5577_SNIFF_IDLE_TICKS 2U

typedef struct {
    uint32_t duration;
    bool level;
} T5577SniffEvent;

typedef struct {
    LfRfid* app;
    FuriThread* thread;
    volatile bool running;

    T5577SniffEvent ring[T5577_SNIFF_RING_SIZE];
    volatile uint16_t head;
    volatile uint16_t tail;
    uint32_t last_high;
    bool has_high;

    T5577SnifferDecoder decoder;
    T5577SniffSession session;

    uint32_t last_password;
    uint32_t captured_count;
    T5577SniffSessionAddResult last_add_result;
    bool has_capture;
    FuriString* display_text;
} LfRfidT5577SniffState;

static LfRfidT5577SniffState* t5577_sniff_state = NULL;

static void lfrfid_t5577_sniff_capture_cb(bool level, uint32_t duration, void* context) {
    LfRfidT5577SniffState* state = context;

    uint32_t pulse_us;
    if(level) {
        state->last_high = duration;
        state->has_high = true;
        pulse_us = duration;
    } else {
        if(!state->has_high || duration <= state->last_high) return;
        pulse_us = duration - state->last_high;
        state->has_high = false;
    }

    uint16_t next_head = (uint16_t)((state->head + 1U) & T5577_SNIFF_RING_MASK);
    if(next_head == state->tail) {
        // Ring full: drop oldest sample safely or ignore incoming
        return;
    }

    state->ring[state->head].level = level;
    state->ring[state->head].duration = pulse_us;
    state->head = next_head;
}

static void
    lfrfid_t5577_sniff_handle_frame(LfRfidT5577SniffState* state, const T5577SniffedFrame* frame) {
    state->last_add_result = t5577_sniff_session_add(&state->session, frame->password);
    state->last_password = frame->password;
    state->captured_count++;
    state->has_capture = true;
    view_dispatcher_send_custom_event(state->app->view_dispatcher, LfRfidEventT5577SniffFound);
}

static int32_t lfrfid_t5577_sniff_worker(void* context) {
    LfRfidT5577SniffState* state = context;
    t5577_sniffer_reset(&state->decoder);

    // Passive listen on 125 kHz antenna using comparator + TIM2 capture (no carrier TX)
    furi_hal_rfid_pins_reset();
    furi_hal_rfid_pin_pull_pulldown();
    furi_hal_rfid_tim_read_capture_start(lfrfid_t5577_sniff_capture_cb, state);

    uint32_t idle_polls = 0;

    while(state->running) {
        bool processed = false;
        while(state->tail != state->head && state->running) {
            T5577SniffEvent ev = state->ring[state->tail];
            state->tail = (uint16_t)((state->tail + 1U) & T5577_SNIFF_RING_MASK);
            processed = true;

            T5577SniffedFrame frame = {0};
            if(t5577_sniffer_feed_pulse(&state->decoder, ev.level, ev.duration, &frame)) {
                lfrfid_t5577_sniff_handle_frame(state, &frame);
            }
        }

        if(processed) {
            idle_polls = 0;
        } else {
            idle_polls++;
            if(idle_polls == T5577_SNIFF_IDLE_TICKS) {
                T5577SniffedFrame frame = {0};
                if(t5577_sniffer_flush(&state->decoder, &frame)) {
                    lfrfid_t5577_sniff_handle_frame(state, &frame);
                }
            }
            furi_delay_ms(T5577_SNIFF_POLL_MS);
        }
    }

    furi_hal_rfid_tim_read_capture_stop();
    furi_hal_rfid_pins_reset();

    return 0;
}

static void lfrfid_t5577_sniff_render(LfRfid* app) {
    Widget* widget = app->widget;
    widget_reset(widget);

    widget_add_string_element(
        widget, 64, 4, AlignCenter, AlignTop, FontPrimary, "T5577 Pass Sniffer");

    if(!t5577_sniff_state || !t5577_sniff_state->has_capture) {
        widget_add_string_multiline_element(
            widget,
            64,
            24,
            AlignCenter,
            AlignTop,
            FontSecondary,
            "Hold Flipper near\nreader/cloner writing\na protected T5577 tag");
    } else {
        const char* status = "Queued (saves on exit)";
        if(t5577_sniff_state->last_add_result == T5577SniffSessionAddDuplicate) {
            status = "Already queued";
        } else if(t5577_sniff_state->last_add_result == T5577SniffSessionAddFull) {
            status = "Queue full (exit to save)";
        }

        furi_string_printf(
            t5577_sniff_state->display_text,
            "Pass: %08lX\n%s\nFrames: %lu (Queued: %lu)",
            (unsigned long)t5577_sniff_state->last_password,
            status,
            (unsigned long)t5577_sniff_state->captured_count,
            (unsigned long)t5577_sniff_state->session.count);

        widget_add_string_multiline_element(
            widget,
            64,
            20,
            AlignCenter,
            AlignTop,
            FontSecondary,
            furi_string_get_cstr(t5577_sniff_state->display_text));
    }
}

void lfrfid_scene_t5577_sniff_on_enter(void* context) {
    LfRfid* app = context;

    t5577_sniff_state = calloc(1, sizeof(LfRfidT5577SniffState));
    t5577_sniff_state->app = app;
    t5577_sniff_state->running = true;
    t5577_sniff_state->display_text = furi_string_alloc();

    lfrfid_t5577_sniff_render(app);
    view_dispatcher_switch_to_view(app->view_dispatcher, LfRfidViewWidget);
    notification_message(app->notifications, &sequence_blink_start_cyan);

    t5577_sniff_state->thread =
        furi_thread_alloc_ex("T5577Sniff", 2048, lfrfid_t5577_sniff_worker, t5577_sniff_state);
    furi_thread_start(t5577_sniff_state->thread);
}

bool lfrfid_scene_t5577_sniff_on_event(void* context, SceneManagerEvent event) {
    LfRfid* app = context;
    bool consumed = false;

    if(event.type == SceneManagerEventTypeCustom) {
        if(event.event == LfRfidEventT5577SniffFound) {
            notification_message(app->notifications, &sequence_success);
            lfrfid_t5577_sniff_render(app);
            consumed = true;
        }
    } else if(event.type == SceneManagerEventTypeBack) {
        if(t5577_sniff_state) {
            t5577_sniff_state->running = false;
        }
        scene_manager_search_and_switch_to_previous_scene(
            app->scene_manager, LfRfidSceneExtraActions);
        consumed = true;
    }

    return consumed;
}

void lfrfid_scene_t5577_sniff_on_exit(void* context) {
    LfRfid* app = context;

    if(t5577_sniff_state) {
        t5577_sniff_state->running = false;
        furi_thread_join(t5577_sniff_state->thread);
        furi_thread_free(t5577_sniff_state->thread);

        if(t5577_sniff_state->session.count > 0) {
            t5577_password_dict_add_user_batch(
                t5577_sniff_state->session.passwords, t5577_sniff_state->session.count, NULL, NULL);
        }

        furi_string_free(t5577_sniff_state->display_text);
        free(t5577_sniff_state);
        t5577_sniff_state = NULL;
    }

    notification_message(app->notifications, &sequence_blink_stop);
    widget_reset(app->widget);
}
