#include "u2f_view.h"

#include <assets_icons.h>
#include <gui/elements.h>
#include <string.h>

struct U2fView {
    View* view;
    U2fViewActionCallback callback;
    void* context;
};

typedef struct {
    U2fViewMsg display_msg;
    char rp_id[48];
    char account[48];
} U2fModel;

static void
    u2f_view_draw_prompt(Canvas* canvas, const char* title, const char* line1, const char* line2) {
    canvas_set_font(canvas, FontPrimary);
    canvas_draw_str_aligned(canvas, 64, 4, AlignCenter, AlignTop, title);

    canvas_set_font(canvas, FontSecondary);
    if(line1 && line1[0]) {
        canvas_draw_str_aligned(canvas, 64, 20, AlignCenter, AlignTop, line1);
    }
    if(line2 && line2[0]) {
        canvas_draw_str_aligned(canvas, 64, 33, AlignCenter, AlignTop, line2);
    }
    elements_button_left(canvas, "Deny");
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

    if(event->type == InputTypeShort) {
        U2fViewMsg msg = U2fMsgNotConnected;
        with_view_model(u2f->view, U2fModel * model, { msg = model->display_msg; }, false);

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
    with_view_model(u2f->view, U2fModel * model, { model->display_msg = msg; }, true);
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
