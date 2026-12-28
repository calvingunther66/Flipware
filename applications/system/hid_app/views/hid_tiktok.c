#include "hid_tiktok.h"
#include "../hid.h"
#include <gui/elements.h>

#include "hid_icons.h"

#define TAG "HidTikTok"

typedef enum {
    HidTikTokSeqIdle = 0,
    HidTikTokSeqResetCorner,
    HidTikTokSeqResetMove1,
    HidTikTokSeqResetMove2,
    HidTikTokSeqDoubleTapWaitRelease1,
    HidTikTokSeqDoubleTapWaitPress2,
    HidTikTokSeqDoubleTapWaitRelease2,
    HidTikTokSeqPauseWaitRelease,
} HidTikTokSeqState;

typedef enum {
    HidTikTokPendingNone = 0,
    HidTikTokPendingOk,
    HidTikTokPendingBack,
    HidTikTokPendingUp,
    HidTikTokPendingDown,
} HidTikTokPendingAction;

struct HidTikTok {
    View* view;
    Hid* hid;
    FuriTimer* timer;
    FuriMutex* seq_mutex;
    HidTikTokSeqState seq_state;
    uint8_t reset_step;
    bool mouse_left_pressed;
    HidTikTokPendingAction pending_action;
};

typedef struct {
    bool left_pressed;
    bool up_pressed;
    bool right_pressed;
    bool down_pressed;
    bool ok_pressed;
    bool connected;
    bool is_cursor_set;
    bool back_mouse_pressed;
} HidTikTokModel;

static void hid_tiktok_draw_callback(Canvas* canvas, void* context) {
    furi_assert(context);
    HidTikTokModel* model = context;

    // Header
#ifdef HID_TRANSPORT_BLE
    if(model->connected) {
        canvas_draw_icon(canvas, 0, 0, &I_Ble_connected_15x15);
    } else {
        canvas_draw_icon(canvas, 0, 0, &I_Ble_disconnected_15x15);
    }
#endif

    canvas_set_font(canvas, FontPrimary);
    elements_multiline_text_aligned(canvas, 17, 3, AlignLeft, AlignTop, "TikTok /");
    elements_multiline_text_aligned(canvas, 3, 18, AlignLeft, AlignTop, "YT Shorts");
    canvas_set_font(canvas, FontSecondary);

    // Keypad circles
    canvas_draw_icon(canvas, 58, 3, &I_OutCircles_70x51);

    // Pause
    if(model->back_mouse_pressed) {
        canvas_set_bitmap_mode(canvas, true);
        canvas_draw_icon(canvas, 107, 33, &I_Pressed_Button_19x19);
        canvas_set_bitmap_mode(canvas, false);
        canvas_set_color(canvas, ColorWhite);
    }
    canvas_draw_icon(canvas, 113, 37, &I_Pause_icon_9x9);
    canvas_set_color(canvas, ColorBlack);

    // Up
    if(model->up_pressed) {
        canvas_set_bitmap_mode(canvas, true);
        canvas_draw_icon(canvas, 68, 6, &I_S_UP_31x15);
        canvas_set_bitmap_mode(canvas, false);
        canvas_set_color(canvas, ColorWhite);
    }
    canvas_draw_icon(canvas, 80, 8, &I_Arr_up_7x9);
    canvas_set_color(canvas, ColorBlack);

    // Down
    if(model->down_pressed) {
        canvas_set_bitmap_mode(canvas, true);
        canvas_draw_icon(canvas, 68, 36, &I_S_DOWN_31x15);
        canvas_set_bitmap_mode(canvas, false);
        canvas_set_color(canvas, ColorWhite);
    }
    canvas_draw_icon(canvas, 80, 40, &I_Arr_dwn_7x9);
    canvas_set_color(canvas, ColorBlack);

    // Left
    if(model->left_pressed) {
        canvas_set_bitmap_mode(canvas, true);
        canvas_draw_icon(canvas, 61, 13, &I_S_LEFT_15x31);
        canvas_set_bitmap_mode(canvas, false);
        canvas_set_color(canvas, ColorWhite);
    }
    canvas_draw_icon(canvas, 64, 25, &I_Voldwn_6x6);
    canvas_set_color(canvas, ColorBlack);

    // Right
    if(model->right_pressed) {
        canvas_set_bitmap_mode(canvas, true);
        canvas_draw_icon(canvas, 91, 13, &I_S_RIGHT_15x31);
        canvas_set_bitmap_mode(canvas, false);
        canvas_set_color(canvas, ColorWhite);
    }
    canvas_draw_icon(canvas, 95, 25, &I_Volup_8x6);
    canvas_set_color(canvas, ColorBlack);

    // Ok
    if(model->ok_pressed) {
        canvas_set_bitmap_mode(canvas, true);
        canvas_draw_icon(canvas, 74, 19, &I_Pressed_Button_19x19);
        canvas_set_bitmap_mode(canvas, false);
        canvas_set_color(canvas, ColorWhite);
    }
    canvas_draw_icon(canvas, 78, 25, &I_Like_def_11x9);
    canvas_set_color(canvas, ColorBlack);

    // Exit
    canvas_draw_icon(canvas, 0, 54, &I_Pin_back_arrow_10x8);
    canvas_set_font(canvas, FontSecondary);
    elements_multiline_text_aligned(canvas, 13, 62, AlignLeft, AlignBottom, "Hold to exit");
}

static void hid_tiktok_schedule_timer(HidTikTok* hid_tiktok, uint32_t delay_ms) {
    uint32_t ticks = furi_ms_to_ticks(delay_ms);
    if(ticks == 0) {
        ticks = 1;
    }
    furi_timer_start(hid_tiktok->timer, ticks);
}

static void hid_tiktok_send_scroll(HidTikTok* hid_tiktok, bool up) {
    if(up) {
        // Emulate up swipe
        hid_hal_mouse_scroll(hid_tiktok->hid, -12);
        hid_hal_mouse_scroll(hid_tiktok->hid, -24);
        hid_hal_mouse_scroll(hid_tiktok->hid, -38);
        hid_hal_mouse_scroll(hid_tiktok->hid, -24);
        hid_hal_mouse_scroll(hid_tiktok->hid, -12);
    } else {
        // Emulate down swipe
        hid_hal_mouse_scroll(hid_tiktok->hid, 12);
        hid_hal_mouse_scroll(hid_tiktok->hid, 24);
        hid_hal_mouse_scroll(hid_tiktok->hid, 38);
        hid_hal_mouse_scroll(hid_tiktok->hid, 24);
        hid_hal_mouse_scroll(hid_tiktok->hid, 12);
    }
}

static void hid_tiktok_start_action_locked(HidTikTok* hid_tiktok, HidTikTokPendingAction action) {
    switch(action) {
    case HidTikTokPendingOk:
        // Delays adjusted for emulation of a finger tap
        hid_hal_mouse_press(hid_tiktok->hid, HID_MOUSE_BTN_LEFT);
        hid_tiktok->mouse_left_pressed = true;
        hid_tiktok->seq_state = HidTikTokSeqDoubleTapWaitRelease1;
        hid_tiktok_schedule_timer(hid_tiktok, 25);
        break;
    case HidTikTokPendingBack:
        // Pause
        hid_hal_mouse_press(hid_tiktok->hid, HID_MOUSE_BTN_LEFT);
        hid_tiktok->mouse_left_pressed = true;
        hid_tiktok->seq_state = HidTikTokSeqPauseWaitRelease;
        hid_tiktok_schedule_timer(hid_tiktok, 50);
        break;
    case HidTikTokPendingUp:
        hid_tiktok_send_scroll(hid_tiktok, true);
        break;
    case HidTikTokPendingDown:
        hid_tiktok_send_scroll(hid_tiktok, false);
        break;
    case HidTikTokPendingNone:
        break;
    }
}

static void hid_tiktok_finish_sequence_locked(HidTikTok* hid_tiktok) {
    HidTikTokPendingAction next = hid_tiktok->pending_action;
    hid_tiktok->seq_state = HidTikTokSeqIdle;
    hid_tiktok->reset_step = 0;
    hid_tiktok->pending_action = HidTikTokPendingNone;
    if(next != HidTikTokPendingNone) {
        hid_tiktok_start_action_locked(hid_tiktok, next);
    }
}

static void hid_tiktok_timer_callback(void* context) {
    furi_assert(context);
    HidTikTok* hid_tiktok = context;

    furi_check(furi_mutex_acquire(hid_tiktok->seq_mutex, FuriWaitForever) == FuriStatusOk);

    switch(hid_tiktok->seq_state) {
    case HidTikTokSeqIdle:
        break;
    case HidTikTokSeqResetCorner:
        if(hid_tiktok->reset_step < 8) {
            hid_hal_mouse_move(hid_tiktok->hid, -127, -127);
            hid_tiktok->reset_step++;
            hid_tiktok_schedule_timer(hid_tiktok, 50);
        } else {
            // Move cursor from the corner
            // Actions split for some mobiles to properly process mouse movements
            hid_hal_mouse_move(hid_tiktok->hid, 10, 60);
            hid_tiktok->seq_state = HidTikTokSeqResetMove1;
            hid_tiktok_schedule_timer(hid_tiktok, 3);
        }
        break;
    case HidTikTokSeqResetMove1:
        hid_hal_mouse_move(hid_tiktok->hid, 0, 60);
        hid_tiktok->seq_state = HidTikTokSeqResetMove2;
        hid_tiktok_schedule_timer(hid_tiktok, 50);
        break;
    case HidTikTokSeqResetMove2:
        hid_tiktok_finish_sequence_locked(hid_tiktok);
        break;
    case HidTikTokSeqDoubleTapWaitRelease1:
        hid_hal_mouse_release(hid_tiktok->hid, HID_MOUSE_BTN_LEFT);
        hid_tiktok->mouse_left_pressed = false;
        hid_tiktok->seq_state = HidTikTokSeqDoubleTapWaitPress2;
        hid_tiktok_schedule_timer(hid_tiktok, 75);
        break;
    case HidTikTokSeqDoubleTapWaitPress2:
        hid_hal_mouse_press(hid_tiktok->hid, HID_MOUSE_BTN_LEFT);
        hid_tiktok->mouse_left_pressed = true;
        hid_tiktok->seq_state = HidTikTokSeqDoubleTapWaitRelease2;
        hid_tiktok_schedule_timer(hid_tiktok, 25);
        break;
    case HidTikTokSeqDoubleTapWaitRelease2:
        hid_hal_mouse_release(hid_tiktok->hid, HID_MOUSE_BTN_LEFT);
        hid_tiktok->mouse_left_pressed = false;
        hid_tiktok_finish_sequence_locked(hid_tiktok);
        break;
    case HidTikTokSeqPauseWaitRelease:
        hid_hal_mouse_release(hid_tiktok->hid, HID_MOUSE_BTN_LEFT);
        hid_tiktok->mouse_left_pressed = false;
        hid_tiktok_finish_sequence_locked(hid_tiktok);
        break;
    }

    furi_check(furi_mutex_release(hid_tiktok->seq_mutex) == FuriStatusOk);
}

static void hid_tiktok_reset_cursor(HidTikTok* hid_tiktok) {
    furi_check(furi_mutex_acquire(hid_tiktok->seq_mutex, FuriWaitForever) == FuriStatusOk);
    if(hid_tiktok->mouse_left_pressed) {
        hid_hal_mouse_release(hid_tiktok->hid, HID_MOUSE_BTN_LEFT);
        hid_tiktok->mouse_left_pressed = false;
    }
    hid_tiktok->pending_action = HidTikTokPendingNone;
    // Set cursor to the phone's left up corner
    // Delays to guarantee one packet per connection interval
    hid_hal_mouse_move(hid_tiktok->hid, -127, -127);
    hid_tiktok->reset_step = 1;
    hid_tiktok->seq_state = HidTikTokSeqResetCorner;
    hid_tiktok_schedule_timer(hid_tiktok, 50);
    furi_check(furi_mutex_release(hid_tiktok->seq_mutex) == FuriStatusOk);
}

static void
    hid_tiktok_enqueue_or_start_action(HidTikTok* hid_tiktok, HidTikTokPendingAction action) {
    furi_check(furi_mutex_acquire(hid_tiktok->seq_mutex, FuriWaitForever) == FuriStatusOk);
    if(hid_tiktok->seq_state == HidTikTokSeqIdle) {
        hid_tiktok_start_action_locked(hid_tiktok, action);
    } else {
        hid_tiktok->pending_action = action;
    }
    furi_check(furi_mutex_release(hid_tiktok->seq_mutex) == FuriStatusOk);
}

static void hid_tiktok_stop_sequence(HidTikTok* hid_tiktok) {
    furi_check(furi_mutex_acquire(hid_tiktok->seq_mutex, FuriWaitForever) == FuriStatusOk);
    bool release_left = hid_tiktok->mouse_left_pressed;
    hid_tiktok->mouse_left_pressed = false;
    hid_tiktok->seq_state = HidTikTokSeqIdle;
    hid_tiktok->reset_step = 0;
    hid_tiktok->pending_action = HidTikTokPendingNone;
    if(release_left) {
        hid_hal_mouse_release(hid_tiktok->hid, HID_MOUSE_BTN_LEFT);
    }
    furi_check(furi_mutex_release(hid_tiktok->seq_mutex) == FuriStatusOk);

    furi_timer_stop(hid_tiktok->timer);
}

static void hid_tiktok_exit_callback(void* context) {
    furi_assert(context);
    HidTikTok* hid_tiktok = context;
    hid_tiktok_stop_sequence(hid_tiktok);
}

static void hid_tiktok_process_press(HidTikTokModel* model, InputEvent* event) {
    if(event->key == InputKeyUp) {
        model->up_pressed = true;
    } else if(event->key == InputKeyDown) {
        model->down_pressed = true;
    } else if(event->key == InputKeyLeft) {
        model->left_pressed = true;
    } else if(event->key == InputKeyRight) {
        model->right_pressed = true;
    } else if(event->key == InputKeyOk) {
        model->ok_pressed = true;
    } else if(event->key == InputKeyBack) {
        model->back_mouse_pressed = true;
    }
}

static void hid_tiktok_process_release(HidTikTokModel* model, InputEvent* event) {
    if(event->key == InputKeyUp) {
        model->up_pressed = false;
    } else if(event->key == InputKeyDown) {
        model->down_pressed = false;
    } else if(event->key == InputKeyLeft) {
        model->left_pressed = false;
    } else if(event->key == InputKeyRight) {
        model->right_pressed = false;
    } else if(event->key == InputKeyOk) {
        model->ok_pressed = false;
    } else if(event->key == InputKeyBack) {
        model->back_mouse_pressed = false;
    }
}

static bool hid_tiktok_input_callback(InputEvent* event, void* context) {
    furi_assert(context);
    HidTikTok* hid_tiktok = context;
    bool consumed = false;

    if(event->type == InputTypePress) {
        bool need_cursor_reset = false;
        with_view_model(
            hid_tiktok->view,
            HidTikTokModel * model,
            {
                hid_tiktok_process_press(model, event);
                if(model->connected && !model->is_cursor_set) {
                    model->is_cursor_set = true;
                    need_cursor_reset = true;
                }
            },
            true);

        if(event->key == InputKeyLeft) {
            hid_hal_consumer_key_press(hid_tiktok->hid, HID_CONSUMER_VOLUME_DECREMENT);
        } else if(event->key == InputKeyRight) {
            hid_hal_consumer_key_press(hid_tiktok->hid, HID_CONSUMER_VOLUME_INCREMENT);
        }

        if(need_cursor_reset) {
            hid_tiktok_reset_cursor(hid_tiktok);
        }
        consumed = true;
    } else if(event->type == InputTypeRelease) {
        with_view_model(
            hid_tiktok->view,
            HidTikTokModel * model,
            { hid_tiktok_process_release(model, event); },
            true);

        if(event->key == InputKeyLeft) {
            hid_hal_consumer_key_release(hid_tiktok->hid, HID_CONSUMER_VOLUME_DECREMENT);
        } else if(event->key == InputKeyRight) {
            hid_hal_consumer_key_release(hid_tiktok->hid, HID_CONSUMER_VOLUME_INCREMENT);
        }
        consumed = true;
    } else if(event->type == InputTypeShort) {
        if(event->key == InputKeyOk) {
            hid_tiktok_enqueue_or_start_action(hid_tiktok, HidTikTokPendingOk);
            consumed = true;
        } else if(event->key == InputKeyUp) {
            hid_tiktok_enqueue_or_start_action(hid_tiktok, HidTikTokPendingUp);
            consumed = true;
        } else if(event->key == InputKeyDown) {
            hid_tiktok_enqueue_or_start_action(hid_tiktok, HidTikTokPendingDown);
            consumed = true;
        } else if(event->key == InputKeyBack) {
            hid_tiktok_enqueue_or_start_action(hid_tiktok, HidTikTokPendingBack);
            consumed = true;
        }
    } else if(event->type == InputTypeLong) {
        if(event->key == InputKeyBack) {
            with_view_model(
                hid_tiktok->view, HidTikTokModel * model, { model->is_cursor_set = false; }, true);
            hid_tiktok_stop_sequence(hid_tiktok);
            hid_hal_consumer_key_release_all(hid_tiktok->hid);
            consumed = false;
        }
    }

    return consumed;
}

HidTikTok* hid_tiktok_alloc(Hid* bt_hid) {
    HidTikTok* hid_tiktok = malloc(sizeof(HidTikTok));
    hid_tiktok->hid = bt_hid;
    hid_tiktok->view = view_alloc();
    hid_tiktok->seq_mutex = furi_mutex_alloc(FuriMutexTypeNormal);
    hid_tiktok->timer = furi_timer_alloc(hid_tiktok_timer_callback, FuriTimerTypeOnce, hid_tiktok);
    hid_tiktok->seq_state = HidTikTokSeqIdle;
    hid_tiktok->reset_step = 0;
    hid_tiktok->mouse_left_pressed = false;
    hid_tiktok->pending_action = HidTikTokPendingNone;

    view_set_context(hid_tiktok->view, hid_tiktok);
    view_allocate_model(hid_tiktok->view, ViewModelTypeLocking, sizeof(HidTikTokModel));
    view_set_draw_callback(hid_tiktok->view, hid_tiktok_draw_callback);
    view_set_input_callback(hid_tiktok->view, hid_tiktok_input_callback);
    view_set_exit_callback(hid_tiktok->view, hid_tiktok_exit_callback);

    return hid_tiktok;
}

void hid_tiktok_free(HidTikTok* hid_tiktok) {
    furi_assert(hid_tiktok);
    hid_tiktok_stop_sequence(hid_tiktok);
    furi_timer_free(hid_tiktok->timer);
    furi_mutex_free(hid_tiktok->seq_mutex);
    view_free(hid_tiktok->view);
    free(hid_tiktok);
}

View* hid_tiktok_get_view(HidTikTok* hid_tiktok) {
    furi_assert(hid_tiktok);
    return hid_tiktok->view;
}

void hid_tiktok_set_connected_status(HidTikTok* hid_tiktok, bool connected) {
    furi_assert(hid_tiktok);
    with_view_model(
        hid_tiktok->view,
        HidTikTokModel * model,
        {
            model->connected = connected;
            model->is_cursor_set = false;
        },
        true);
    if(!connected) {
        hid_tiktok_stop_sequence(hid_tiktok);
    }
}
