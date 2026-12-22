#include "../lfrfid_i.h"
#include <bit_lib.h>
#include <lib/lfrfid/tools/t5577.h>

typedef struct {
    LfRfid* app;
    FuriThread* thread;
    volatile bool running;
} LfRfidT5577ReadState;

static LfRfidT5577ReadState* t5577_read_state = NULL;

static int32_t lfrfid_t5577_read_worker(void* context) {
    LfRfidT5577ReadState* state = context;
    LfRfid* app = state->app;

    bool with_pass = app->t5577_dump.with_password;
    uint32_t password = with_pass ? bit_lib_bytes_to_num_be(app->password, 4) : 0;
    app->t5577_dump.password = password;

    while(state->running) {
        LFRFIDT5577 page0 = {0};
        LFRFIDT5577 page1 = {0};

        bool p0_ok = t5577_read_page(&page0, 0, with_pass, password);
        if(!state->running) break;

        bool p1_ok = t5577_read_page(&page1, 1, with_pass, password);
        if(!state->running) break;

        if(p0_ok || p1_ok) {
            app->t5577_dump.page[0] = page0;
            app->t5577_dump.page[1] = page1;
            view_dispatcher_send_custom_event(app->view_dispatcher, LfRfidEventT5577ReadOK);
            break;
        }

        furi_delay_ms(50);
    }

    return 0;
}

void lfrfid_scene_t5577_read_on_enter(void* context) {
    LfRfid* app = context;
    Popup* popup = app->popup;

    popup_set_icon(popup, 0, 8, &I_NFC_manual_60x50);
    popup_set_header(popup, "Read T5577", 94, 16, AlignCenter, AlignTop);
    popup_set_text(
        popup,
        app->t5577_dump.with_password ? "Apply tag to\nFlipper's back\n(Password)" :
                                        "Apply tag to\nFlipper's back",
        94,
        30,
        AlignCenter,
        AlignTop);

    view_dispatcher_switch_to_view(app->view_dispatcher, LfRfidViewPopup);
    notification_message(app->notifications, &sequence_blink_start_cyan);

    t5577_read_state = malloc(sizeof(LfRfidT5577ReadState));
    t5577_read_state->app = app;
    t5577_read_state->running = true;
    t5577_read_state->thread =
        furi_thread_alloc_ex("T5577Read", 1536, lfrfid_t5577_read_worker, t5577_read_state);
    furi_thread_start(t5577_read_state->thread);
}

bool lfrfid_scene_t5577_read_on_event(void* context, SceneManagerEvent event) {
    LfRfid* app = context;
    bool consumed = false;

    if(event.type == SceneManagerEventTypeCustom) {
        if(event.event == LfRfidEventT5577ReadOK) {
            notification_message(app->notifications, &sequence_success);
            scene_manager_next_scene(app->scene_manager, LfRfidSceneT5577DumpView);
            consumed = true;
        }
    } else if(event.type == SceneManagerEventTypeBack) {
        scene_manager_search_and_switch_to_previous_scene(
            app->scene_manager, LfRfidSceneT5577DumpMode);
        consumed = true;
    }

    return consumed;
}

void lfrfid_scene_t5577_read_on_exit(void* context) {
    LfRfid* app = context;

    if(t5577_read_state) {
        t5577_read_state->running = false;
        furi_thread_join(t5577_read_state->thread);
        furi_thread_free(t5577_read_state->thread);
        free(t5577_read_state);
        t5577_read_state = NULL;
    }

    notification_message(app->notifications, &sequence_blink_stop);
    popup_reset(app->popup);
}
