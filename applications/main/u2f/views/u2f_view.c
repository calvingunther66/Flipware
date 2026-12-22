#include "u2f_view.h"

#include <assets_icons.h>
#include <gui/elements.h>
#include <stdio.h>
#include <string.h>

#define UV_PIN_MIN_LEN                 4U
#define UV_PIN_MAX_LEN                 8U
#define U2F_VIEW_PROMPT_TEXT_MAX_WIDTH 120U

struct U2fView {
    View* view;
    U2fViewActionCallback callback;
    void* context;
};

typedef struct {
    U2fViewMsg display_msg;
    char rp_id[48];
    char account[48];
    char uv_title[32];
    char uv_back_hint[16];
    char uv_seq[UV_PIN_MAX_LEN + 1];
    uint8_t uv_len;
    uint8_t uv_retries;
    bool uv_retry_warning;
} U2fModel;

static void u2f_view_draw_fitted_line(Canvas* canvas, int32_t y, const char* text) {
    if(!text || !text[0]) return;
    FuriString* fitted = furi_string_alloc_set_str(text);
    elements_string_fit_width(canvas, fitted, U2F_VIEW_PROMPT_TEXT_MAX_WIDTH);
    canvas_draw_str_aligned(canvas, 64, y, AlignCenter, AlignTop, furi_string_get_cstr(fitted));
    furi_string_free(fitted);
}

static void u2f_view_draw_back_hint(Canvas* canvas, const char* label) {
    canvas_draw_icon(canvas, 0, 54, &I_Pin_back_arrow_10x8);
    canvas_draw_str_aligned(canvas, 12, 61, AlignLeft, AlignBottom, label);
}

static void
    u2f_view_draw_prompt(Canvas* canvas, const char* title, const char* line1, const char* line2) {
    canvas_set_font(canvas, FontPrimary);
    canvas_draw_str_aligned(canvas, 64, 4, AlignCenter, AlignTop, title);

    canvas_set_font(canvas, FontSecondary);
    u2f_view_draw_fitted_line(canvas, 20, line1);
    u2f_view_draw_fitted_line(canvas, 33, line2);
    u2f_view_draw_back_hint(canvas, "Deny");
    elements_button_center(canvas, "OK");
}

static void u2f_view_draw_callback(Canvas* canvas, void* _model) {
    U2fModel* model = _model;

    if(model->display_msg == U2fMsgFido2Create) {
        u2f_view_draw_prompt(canvas, "Create passkey?", model->rp_id, model->account);
        return;
    } else if(model->display_msg == U2fMsgFido2SignIn) {
        u2f_view_draw_prompt(canvas, "Sign in?", model->rp_id, model->account);
        return;
    } else if(model->display_msg == U2fMsgFido2Reset) {
        u2f_view_draw_prompt(canvas, "Reset passkeys?", model->rp_id, model->account);
        return;
    } else if(model->display_msg == U2fMsgFido2Select) {
        u2f_view_draw_prompt(canvas, "Security Key", model->rp_id, model->account);
        return;
    } else if(model->display_msg == U2fMsgFido2UvPin) {
        canvas_set_font(canvas, FontPrimary);
        canvas_draw_str_aligned(
            canvas,
            64,
            4,
            AlignCenter,
            AlignTop,
            model->uv_title[0] ? model->uv_title : "Enter Device PIN");

        canvas_set_font(canvas, FontSecondary);
        if(model->uv_retry_warning) {
            char warn[32];
            snprintf(warn, sizeof(warn), "Wrong PIN! (%u left)", (unsigned)model->uv_retries);
            canvas_draw_str_aligned(canvas, 64, 18, AlignCenter, AlignTop, warn);
        } else if(model->rp_id[0]) {
            u2f_view_draw_fitted_line(canvas, 18, model->rp_id);
        }

        char dots[32] = {0};
        size_t pos = 0;
        for(uint8_t i = 0; i < UV_PIN_MAX_LEN; i++) {
            if(i > 0) dots[pos++] = ' ';
            dots[pos++] = (i < model->uv_len) ? '*' : '_';
        }
        canvas_set_font(canvas, FontPrimary);
        canvas_draw_str_aligned(canvas, 64, 32, AlignCenter, AlignTop, dots);

        canvas_set_font(canvas, FontSecondary);
        const char* empty_back_hint = model->uv_back_hint[0] ? model->uv_back_hint : "Deny";
        u2f_view_draw_back_hint(canvas, model->uv_len > 0 ? "Del" : empty_back_hint);
        elements_button_center(canvas, model->uv_len >= UV_PIN_MIN_LEN ? "Hold OK" : "4-8 keys");
        return;
    }

    canvas_draw_icon(canvas, 8, 14, &I_Drive_112x35);
    canvas_set_font(canvas, FontSecondary);

    if(model->display_msg == U2fMsgNotConnected) {
        canvas_draw_icon(canvas, 22, 15, &I_Connect_me_62x31);
        canvas_draw_str_aligned(canvas, 128 / 2, 3, AlignCenter, AlignTop, "Connect to a device");
        elements_button_right(canvas, "Menu");
    } else if(model->display_msg == U2fMsgIdle) {
        canvas_draw_icon(canvas, 22, 15, &I_Connected_62x31);
        canvas_draw_str_aligned(canvas, 128 / 2, 3, AlignCenter, AlignTop, "Connected!");
        elements_button_right(canvas, "Menu");
    } else if(model->display_msg == U2fMsgRegister) {
        elements_button_center(canvas, "OK");
        canvas_draw_icon(canvas, 22, 15, &I_Auth_62x31);
        canvas_draw_str_aligned(canvas, 128 / 2, 3, AlignCenter, AlignTop, "Press OK to register");
    } else if(model->display_msg == U2fMsgAuth) {
        elements_button_center(canvas, "OK");
        canvas_draw_icon(canvas, 22, 15, &I_Auth_62x31);
        canvas_draw_str_aligned(
            canvas, 128 / 2, 3, AlignCenter, AlignTop, "Press OK to authenticate");
    } else if(model->display_msg == U2fMsgSuccess) {
        canvas_draw_icon(canvas, 22, 15, &I_Connected_62x31);
        canvas_draw_str_aligned(
            canvas, 128 / 2, 3, AlignCenter, AlignTop, "Authentication successful!");
    } else if(model->display_msg == U2fMsgError) {
        canvas_draw_icon(canvas, 22, 15, &I_Error_62x31);
        canvas_draw_str_aligned(canvas, 128 / 2, 3, AlignCenter, AlignTop, "Certificate error");
    } else if(model->display_msg == U2fMsgLocked) {
        canvas_draw_icon(canvas, 22, 15, &I_Error_62x31);
        canvas_draw_str_aligned(canvas, 128 / 2, 3, AlignCenter, AlignTop, "Unlock Flipper first");
        elements_button_right(canvas, "Menu");
    }
}

static bool u2f_view_is_fido2_prompt(U2fViewMsg msg) {
    return msg == U2fMsgFido2Create || msg == U2fMsgFido2SignIn || msg == U2fMsgFido2Reset ||
           msg == U2fMsgFido2Select;
}

static bool u2f_view_input_callback(InputEvent* event, void* context) {
    furi_assert(context);
    U2fView* u2f = context;
    bool consumed = false;

    U2fViewMsg msg = U2fMsgNotConnected;
    with_view_model(u2f->view, U2fModel * model, { msg = model->display_msg; }, false);

    // Only the physical buttons count: RPC, `input send`, ASCII fallback and
    // expansion modules all inject events marked as software.
    if(event->sequence_source != INPUT_SEQUENCE_SOURCE_HARDWARE) {
        if(msg == U2fMsgFido2UvPin || u2f_view_is_fido2_prompt(msg) || msg == U2fMsgRegister ||
           msg == U2fMsgAuth) {
            return true;
        }
        return false;
    }

    if(msg == U2fMsgFido2UvPin) {
        if(event->type == InputTypeLong && event->key == InputKeyOk) {
            bool can_submit = false;
            with_view_model(
                u2f->view,
                U2fModel * model,
                { can_submit = (model->uv_len >= UV_PIN_MIN_LEN); },
                false);
            if(can_submit && u2f->callback) {
                u2f->callback(U2fViewActionUvSubmit, u2f->context);
            }
            return true;
        }
        if(event->type == InputTypeLong && event->key == InputKeyBack) {
            with_view_model(
                u2f->view,
                U2fModel * model,
                {
                    memset(model->uv_seq, 0, sizeof(model->uv_seq));
                    model->uv_len = 0;
                },
                true);
            if(u2f->callback) {
                u2f->callback(U2fViewActionBack, u2f->context);
            }
            return true;
        }
        if(event->type == InputTypeShort) {
            char ch = 0;
            if(event->key == InputKeyUp)
                ch = 'U';
            else if(event->key == InputKeyDown)
                ch = 'D';
            else if(event->key == InputKeyLeft)
                ch = 'L';
            else if(event->key == InputKeyRight)
                ch = 'R';
            else if(event->key == InputKeyOk)
                ch = 'O';

            if(ch != 0) {
                with_view_model(
                    u2f->view,
                    U2fModel * model,
                    {
                        if(model->uv_len < UV_PIN_MAX_LEN) {
                            model->uv_seq[model->uv_len++] = ch;
                            model->uv_seq[model->uv_len] = '\0';
                        }
                    },
                    true);
                return true;
            } else if(event->key == InputKeyBack) {
                bool had_chars = false;
                with_view_model(
                    u2f->view,
                    U2fModel * model,
                    {
                        if(model->uv_len > 0) {
                            model->uv_len--;
                            model->uv_seq[model->uv_len] = '\0';
                            had_chars = true;
                        }
                    },
                    true);
                if(!had_chars && u2f->callback) {
                    u2f->callback(U2fViewActionBack, u2f->context);
                }
                return true;
            }
        }
        return false;
    }

    if(event->type == InputTypeShort) {
        if(event->key == InputKeyOk) {
            consumed = true;
            if(u2f->callback) u2f->callback(U2fViewActionOk, u2f->context);
        } else if(event->key == InputKeyRight && !u2f_view_is_fido2_prompt(msg)) {
            consumed = true;
            if(u2f->callback) u2f->callback(U2fViewActionMenu, u2f->context);
        } else if(event->key == InputKeyBack && u2f_view_is_fido2_prompt(msg)) {
            consumed = true;
            if(u2f->callback) u2f->callback(U2fViewActionBack, u2f->context);
        }
    }

    return consumed;
}

U2fView* u2f_view_alloc(void) {
    U2fView* u2f = malloc(sizeof(U2fView));

    u2f->view = view_alloc();
    view_allocate_model(u2f->view, ViewModelTypeLocking, sizeof(U2fModel));
    view_set_context(u2f->view, u2f);
    view_set_draw_callback(u2f->view, u2f_view_draw_callback);
    view_set_input_callback(u2f->view, u2f_view_input_callback);

    return u2f;
}

void u2f_view_free(U2fView* u2f) {
    furi_assert(u2f);
    view_free(u2f->view);
    free(u2f);
}

View* u2f_view_get_view(U2fView* u2f) {
    furi_assert(u2f);
    return u2f->view;
}

void u2f_view_set_action_callback(U2fView* u2f, U2fViewActionCallback callback, void* context) {
    furi_assert(u2f);
    with_view_model(
        u2f->view,
        U2fModel * model,
        {
            UNUSED(model);
            u2f->callback = callback;
            u2f->context = context;
        },
        false);
}

void u2f_view_set_state(U2fView* u2f, U2fViewMsg msg) {
    with_view_model(
        u2f->view,
        U2fModel * model,
        {
            if(model->display_msg == U2fMsgFido2UvPin && msg != U2fMsgFido2UvPin) {
                memset(model->uv_seq, 0, sizeof(model->uv_seq));
                model->uv_len = 0;
            }
            model->display_msg = msg;
        },
        true);
}

void u2f_view_set_prompt_info(U2fView* u2f, const char* rp_id, const char* account) {
    with_view_model(
        u2f->view,
        U2fModel * model,
        {
            memset(model->rp_id, 0, sizeof(model->rp_id));
            memset(model->account, 0, sizeof(model->account));
            if(rp_id) strncpy(model->rp_id, rp_id, sizeof(model->rp_id) - 1);
            if(account) strncpy(model->account, account, sizeof(model->account) - 1);
        },
        true);
}

void u2f_view_set_uv_prompt(
    U2fView* u2f,
    const char* title,
    const char* rp_id,
    uint8_t retries_left,
    bool retry_warning,
    const char* back_hint) {
    with_view_model(
        u2f->view,
        U2fModel * model,
        {
            memset(model->uv_title, 0, sizeof(model->uv_title));
            memset(model->uv_back_hint, 0, sizeof(model->uv_back_hint));
            memset(model->rp_id, 0, sizeof(model->rp_id));
            memset(model->uv_seq, 0, sizeof(model->uv_seq));
            model->uv_len = 0;
            model->uv_retries = retries_left;
            model->uv_retry_warning = retry_warning;
            if(title) strncpy(model->uv_title, title, sizeof(model->uv_title) - 1);
            if(back_hint && back_hint[0]) {
                strncpy(model->uv_back_hint, back_hint, sizeof(model->uv_back_hint) - 1);
            }
            if(rp_id) strncpy(model->rp_id, rp_id, sizeof(model->rp_id) - 1);
            model->display_msg = U2fMsgFido2UvPin;
        },
        true);
}

void u2f_view_get_uv_seq(U2fView* u2f, char* out_seq, size_t cap) {
    if(!u2f || !out_seq || cap == 0) return;
    with_view_model(
        u2f->view,
        U2fModel * model,
        {
            memset(out_seq, 0, cap);
            strncpy(out_seq, model->uv_seq, cap - 1);
            memset(model->uv_seq, 0, sizeof(model->uv_seq));
            model->uv_len = 0;
        },
        false);
}

void u2f_view_clear_uv_seq(U2fView* u2f) {
    if(!u2f) return;
    with_view_model(
        u2f->view,
        U2fModel * model,
        {
            memset(model->uv_seq, 0, sizeof(model->uv_seq));
            model->uv_len = 0;
        },
        false);
}
