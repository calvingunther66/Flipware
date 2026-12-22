#pragma once

#include <gui/view.h>

typedef enum {
    U2fViewActionOk,
    U2fViewActionBack,
    U2fViewActionMenu,
    U2fViewActionUvSubmit,
} U2fViewAction;

typedef void (*U2fViewActionCallback)(U2fViewAction action, void* context);

typedef enum {
    U2fMsgNotConnected,
    U2fMsgIdle,
    U2fMsgRegister,
    U2fMsgAuth,
    U2fMsgSuccess,
    U2fMsgError,
    U2fMsgFido2Create,
    U2fMsgFido2SignIn,
    U2fMsgFido2Reset,
    U2fMsgFido2Select,
    U2fMsgFido2UvPin,
    U2fMsgLocked,
} U2fViewMsg;

typedef struct U2fView U2fView;

U2fView* u2f_view_alloc(void);

void u2f_view_free(U2fView* u2f);

View* u2f_view_get_view(U2fView* u2f);

void u2f_view_set_action_callback(U2fView* u2f, U2fViewActionCallback callback, void* context);

void u2f_view_set_state(U2fView* u2f, U2fViewMsg msg);

void u2f_view_set_prompt_info(U2fView* u2f, const char* rp_id, const char* account);

void u2f_view_set_uv_prompt(
    U2fView* u2f,
    const char* title,
    const char* rp_id,
    uint8_t retries_left,
    bool retry_warning,
    const char* back_hint);

void u2f_view_get_uv_seq(U2fView* u2f, char* out_seq, size_t cap);

void u2f_view_clear_uv_seq(U2fView* u2f);
