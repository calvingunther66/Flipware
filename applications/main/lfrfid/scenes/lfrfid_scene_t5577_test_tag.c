#include "../lfrfid_i.h"
#include "../t5577_tag_test.h"
#include <bit_lib.h>

typedef struct {
    LfRfid* app;
    FuriThread* thread;
    volatile bool running;
    bool thread_started;
    T5577ProbeInfo info;
    FuriString* text;
} LfRfidT5577TestState;

static LfRfidT5577TestState* t5577_test_state = NULL;

static int32_t lfrfid_t5577_test_worker(void* context) {
    LfRfidT5577TestState* state = context;
    LfRfid* app = state->app;

    uint32_t custom_pass = (uint32_t)bit_lib_bytes_to_num_be(app->password, 4);
    t5577_probe_tag(&state->running, custom_pass, NULL, &state->info);

    if(state->running) {
        view_dispatcher_send_custom_event(app->view_dispatcher, LfRfidEventT5577TestDone);
    }

    return 0;
}

static void lfrfid_t5577_test_stop_worker(void) {
    if(t5577_test_state && t5577_test_state->thread_started) {
        t5577_test_state->running = false;
        furi_thread_join(t5577_test_state->thread);
        furi_thread_free(t5577_test_state->thread);
        t5577_test_state->thread = NULL;
        t5577_test_state->thread_started = false;
    }
}

static void lfrfid_t5577_test_start_probe(LfRfid* app) {
    lfrfid_t5577_test_stop_worker();

    Popup* popup = app->popup;
    popup_reset(popup);
    popup_set_icon(popup, 0, 8, &I_NFC_manual_60x50);
    popup_set_header(popup, "Testing Tag", 94, 16, AlignCenter, AlignTop);
    popup_set_text(popup, "Apply tag to\nFlipper's back", 94, 30, AlignCenter, AlignTop);

    view_dispatcher_switch_to_view(app->view_dispatcher, LfRfidViewPopup);
    notification_message(app->notifications, &sequence_blink_start_cyan);

    t5577_test_state->running = true;
    t5577_test_state->thread =
        furi_thread_alloc_ex("T5577Test", 2048, lfrfid_t5577_test_worker, t5577_test_state);
    t5577_test_state->thread_started = true;
    furi_thread_start(t5577_test_state->thread);
}

static void lfrfid_t5577_test_show_result(LfRfid* app) {
    Widget* widget = app->widget;
    widget_reset(widget);

    const T5577ProbeInfo* info = &t5577_test_state->info;
    const char* header = "Not a T5577 Tag";

    if(info->result == T5577ProbeResultUnprotected) {
        header = "T5577 Unprotected";
        furi_string_printf(
            t5577_test_state->text,
            "Writable T5577 detected\nPassword: None\nBlock 0: %08lX",
            (unsigned long)info->block0);
        notification_message(app->notifications, &sequence_success);
    } else if(info->result == T5577ProbeResultPasswordProtected) {
        header = "T5577 Protected";
        if(info->password_known) {
            furi_string_printf(
                t5577_test_state->text,
                "Password-protected T5577\nPass: %08lX\nBlock 0: %08lX",
                (unsigned long)info->password,
                (unsigned long)info->block0);
        } else if(info->has_block0) {
            furi_string_printf(
                t5577_test_state->text,
                "Password-protected T5577\nBlock 0: %08lX",
                (unsigned long)info->block0);
        } else {
            furi_string_set(t5577_test_state->text, "Password-protected T5577\nPassword unknown");
        }
        notification_message(app->notifications, &sequence_single_vibro);
    } else {
        header = "No T5577 Found";
        furi_string_set(t5577_test_state->text, "Tag absent, non-T5577,\nor unknown password");
        notification_message(app->notifications, &sequence_error);
    }

    widget_add_string_element(widget, 64, 4, AlignCenter, AlignTop, FontPrimary, header);
    widget_add_string_multiline_element(
        widget,
        64,
        20,
        AlignCenter,
        AlignTop,
        FontSecondary,
        furi_string_get_cstr(t5577_test_state->text));
    widget_add_button_element(widget, GuiButtonTypeRight, "Retry", lfrfid_widget_callback, app);

    view_dispatcher_switch_to_view(app->view_dispatcher, LfRfidViewWidget);
}

void lfrfid_scene_t5577_test_tag_on_enter(void* context) {
    LfRfid* app = context;

    t5577_test_state = calloc(1, sizeof(LfRfidT5577TestState));
    t5577_test_state->app = app;
    t5577_test_state->text = furi_string_alloc();

    lfrfid_t5577_test_start_probe(app);
}

bool lfrfid_scene_t5577_test_tag_on_event(void* context, SceneManagerEvent event) {
    LfRfid* app = context;
    bool consumed = false;

    if(event.type == SceneManagerEventTypeCustom) {
        if(event.event == LfRfidEventT5577TestDone) {
            notification_message(app->notifications, &sequence_blink_stop);
            lfrfid_t5577_test_stop_worker();
            lfrfid_t5577_test_show_result(app);
            consumed = true;
        } else if(event.event == GuiButtonTypeRight) {
            lfrfid_t5577_test_start_probe(app);
            consumed = true;
        }
    } else if(event.type == SceneManagerEventTypeBack) {
        if(t5577_test_state) {
            t5577_test_state->running = false;
        }
        scene_manager_search_and_switch_to_previous_scene(
            app->scene_manager, LfRfidSceneExtraActions);
        consumed = true;
    }

    return consumed;
}

void lfrfid_scene_t5577_test_tag_on_exit(void* context) {
    LfRfid* app = context;

    if(t5577_test_state) {
        lfrfid_t5577_test_stop_worker();
        furi_string_free(t5577_test_state->text);
        free(t5577_test_state);
        t5577_test_state = NULL;
    }

    notification_message(app->notifications, &sequence_blink_stop);
    popup_reset(app->popup);
    widget_reset(app->widget);
}
