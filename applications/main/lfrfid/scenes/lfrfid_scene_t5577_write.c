#include "../lfrfid_i.h"
#include <bit_lib.h>
#include <lib/lfrfid/tools/t5577.h>

typedef struct {
    LfRfid* app;
    FuriThread* thread;
    volatile bool finished;
} LfRfidT5577WriteState;

static LfRfidT5577WriteState* t5577_write_state = NULL;

static bool lfrfid_t5577_write_and_verify(LfRfid* app) {
    LfRfidT5577Dump* dump = &app->t5577_dump;
    bool with_pass = dump->with_password;
    uint32_t password = with_pass ? bit_lib_bytes_to_num_be(app->password, 4) : 0;
    dump->password = password;

    // Write Page 1 blocks first if any are masked (lock_bit is always false in t5577_write_with_mask)
    if(dump->page[1].mask != 0) {
        LFRFIDT5577 page1 = dump->page[1];
        page1.mask &= 0x0FU;
        t5577_write_with_mask(&page1, 1, with_pass, password);
        furi_delay_ms(8);
    }

    // Write Page 0 data blocks (1..7) before Block 0 config so password/modulation changes apply last
    if(dump->page[0].mask & 0xFEU) {
        LFRFIDT5577 page0_data = dump->page[0];
        page0_data.mask &= 0xFEU;
        t5577_write_with_mask(&page0_data, 0, with_pass, password);
        furi_delay_ms(8);
    }

    if(dump->page[0].mask & 0x01U) {
        LFRFIDT5577 page0_cfg = dump->page[0];
        page0_cfg.mask = 0x01U;
        t5577_write_with_mask(&page0_cfg, 0, with_pass, password);
        furi_delay_ms(16);
    }

    // Determine post-write password state for verification re-read
    bool verify_with_pass = with_pass;
    uint32_t verify_pass = password;
    if(dump->page[0].mask & 0x01U) {
        if(dump->page[0].block[0] & LFRFID_T5577_PWD) {
            verify_with_pass = true;
            if(dump->page[0].mask & 0x80U) {
                verify_pass = dump->page[0].block[7];
            }
        } else {
            verify_with_pass = false;
            verify_pass = 0;
        }
    }

    // Verify by re-reading written Page 0 blocks
    bool verified = true;
    for(uint8_t i = 0; i < T5577_BLOCKS_IN_PAGE_0; i++) {
        if(!(dump->page[0].mask & (1U << i))) continue;
        uint32_t read_val = 0;
        if(!t5577_read_block(0, i, verify_with_pass, verify_pass, &read_val) ||
           read_val != dump->page[0].block[i]) {
            verified = false;
            break;
        }
    }

    // If only Page 1 blocks were written, verify Page 1 blocks
    if(verified && dump->page[0].mask == 0) {
        for(uint8_t i = 0; i < T5577_BLOCKS_IN_PAGE_1; i++) {
            if(!(dump->page[1].mask & (1U << i))) continue;
            uint32_t read_val = 0;
            if(!t5577_read_block(1, i, verify_with_pass, verify_pass, &read_val) ||
               read_val != dump->page[1].block[i]) {
                verified = false;
                break;
            }
        }
    }

    return verified;
}

static int32_t lfrfid_t5577_write_worker(void* context) {
    LfRfidT5577WriteState* state = context;
    LfRfid* app = state->app;

    bool ok = lfrfid_t5577_write_and_verify(app);
    state->finished = true;
    view_dispatcher_send_custom_event(
        app->view_dispatcher, ok ? LfRfidEventT5577WriteOK : LfRfidEventT5577WriteError);

    return 0;
}

static void lfrfid_scene_t5577_write_dialog_callback(DialogExResult result, void* context) {
    LfRfid* app = context;
    view_dispatcher_send_custom_event(app->view_dispatcher, result);
}

static void lfrfid_t5577_write_stop_worker(void) {
    if(t5577_write_state) {
        furi_thread_join(t5577_write_state->thread);
        furi_thread_free(t5577_write_state->thread);
        free(t5577_write_state);
        t5577_write_state = NULL;
    }
}

static void lfrfid_t5577_write_start(LfRfid* app) {
    Popup* popup = app->popup;

    popup_reset(popup);
    popup_set_header(popup, "Writing\nT5577 Dump", 90, 26, AlignCenter, AlignCenter);
    popup_set_icon(popup, 0, 3, &I_RFIDDolphinSend_97x61);
    popup_set_text(popup, "Don't move tag", 90, 52, AlignCenter, AlignCenter);

    view_dispatcher_switch_to_view(app->view_dispatcher, LfRfidViewPopup);
    notification_message(app->notifications, &sequence_blink_start_magenta);

    t5577_write_state = malloc(sizeof(LfRfidT5577WriteState));
    t5577_write_state->app = app;
    t5577_write_state->finished = false;
    t5577_write_state->thread =
        furi_thread_alloc_ex("T5577Write", 1536, lfrfid_t5577_write_worker, t5577_write_state);
    furi_thread_start(t5577_write_state->thread);
}

void lfrfid_scene_t5577_write_on_enter(void* context) {
    LfRfid* app = context;
    lfrfid_t5577_write_start(app);
}

bool lfrfid_scene_t5577_write_on_event(void* context, SceneManagerEvent event) {
    LfRfid* app = context;
    Popup* popup = app->popup;
    bool consumed = false;

    if(event.type == SceneManagerEventTypeCustom) {
        if(event.event == LfRfidEventT5577WriteOK) {
            notification_message(app->notifications, &sequence_blink_stop);
            notification_message(app->notifications, &sequence_success);
            notification_message_block(app->notifications, &sequence_set_green_255);

            popup_reset(popup);
            popup_set_header(popup, "Success!", 75, 10, AlignLeft, AlignTop);
            popup_set_icon(popup, 0, 9, &I_DolphinSuccess_91x55);
            popup_set_context(popup, app);
            popup_set_callback(popup, lfrfid_popup_timeout_callback);
            popup_set_timeout(popup, 1500);
            popup_enable_timeout(popup);
            consumed = true;
        } else if(event.event == LfRfidEventT5577WriteError) {
            notification_message(app->notifications, &sequence_blink_stop);
            notification_message(app->notifications, &sequence_error);
            notification_message(app->notifications, &sequence_blink_start_red);

            popup_reset(popup);
            DialogEx* dialog_ex = app->dialog_ex;
            dialog_ex_reset(dialog_ex);
            dialog_ex_set_header(dialog_ex, "Write Failed", 3, 3, AlignLeft, AlignTop);
            dialog_ex_set_text(
                dialog_ex, "Verify failed.\nCheck tag & pass", 3, 17, AlignLeft, AlignTop);
            dialog_ex_set_icon(dialog_ex, 83, 8, &I_WarningDolphinFlip_45x42);
            dialog_ex_set_left_button_text(dialog_ex, "Back");
            dialog_ex_set_right_button_text(dialog_ex, "Retry");
            dialog_ex_set_context(dialog_ex, app);
            dialog_ex_set_result_callback(dialog_ex, lfrfid_scene_t5577_write_dialog_callback);
            view_dispatcher_switch_to_view(app->view_dispatcher, LfRfidViewDialogEx);
            consumed = true;
        } else if(event.event == DialogExResultLeft) {
            scene_manager_search_and_switch_to_previous_scene(
                app->scene_manager, LfRfidSceneT5577DumpMode);
            consumed = true;
        } else if(event.event == DialogExResultRight) {
            if(!t5577_write_state || t5577_write_state->finished) {
                lfrfid_t5577_write_stop_worker();
                notification_message(app->notifications, &sequence_blink_stop);
                dialog_ex_reset(app->dialog_ex);
                lfrfid_t5577_write_start(app);
            }
            consumed = true;
        } else if(event.event == LfRfidEventPopupClosed) {
            if(!scene_manager_search_and_switch_to_previous_scene(
                   app->scene_manager, LfRfidSceneExtraActions)) {
                scene_manager_search_and_switch_to_previous_scene(
                    app->scene_manager, LfRfidSceneT5577DumpView);
            }
            consumed = true;
        }
    } else if(event.type == SceneManagerEventTypeBack) {
        if(t5577_write_state && !t5577_write_state->finished) {
            consumed = true; // Wait for active RFID write to finish cleanly
        } else {
            scene_manager_search_and_switch_to_previous_scene(
                app->scene_manager, LfRfidSceneT5577DumpMode);
            consumed = true;
        }
    }

    return consumed;
}

void lfrfid_scene_t5577_write_on_exit(void* context) {
    LfRfid* app = context;

    lfrfid_t5577_write_stop_worker();

    notification_message(app->notifications, &sequence_blink_stop);
    notification_message_block(app->notifications, &sequence_reset_green);
    popup_reset(app->popup);
    dialog_ex_reset(app->dialog_ex);
}
