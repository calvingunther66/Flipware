#pragma once

#include "ctap1/u2f.h"
#include "ctap2/ctap2.h"
#include "scenes/u2f_scene.h"
#include "transport/ctaphid.h"
#include "u2f_app.h"
#include "views/u2f_view.h"

#include <assets_icons.h>
#include <dialogs/dialogs.h>
#include <gui/gui.h>
#include <gui/modules/dialog_ex.h>
#include <gui/modules/submenu.h>
#include <gui/modules/text_input.h>
#include <gui/modules/widget.h>
#include <gui/scene_manager.h>
#include <gui/view_dispatcher.h>
#include <notification/notification_messages.h>

typedef enum {
    U2fAppErrorNoFiles,
    U2fAppErrorRollback,
} U2fAppError;

typedef enum {
    U2fCustomEventNone,

    U2fCustomEventConnect,
    U2fCustomEventDisconnect,
    U2fCustomEventDataError,

    U2fCustomEventRegister,
    U2fCustomEventAuth,
    U2fCustomEventAuthSuccess,
    U2fCustomEventWink,

    U2fCustomEventTimeout,
    U2fCustomEventConfirm,
    U2fCustomEventDeny,
    U2fCustomEventOpenMenu,

    U2fCustomEventFido2Prompt,
    U2fCustomEventFido2PromptEnd,
    U2fCustomEventFido2UvPrompt,
    U2fCustomEventFido2UvSubmit,
    U2fCustomEventFido2Success,
    U2fCustomEventFido2Locked,

    U2fCustomEventPinEntered,
    U2fCustomEventErrorBack,
} U2fCustomEvent;

typedef enum {
    U2fAppViewError,
    U2fAppViewMain,
    U2fAppViewSubmenu,
    U2fAppViewWidget,
    U2fAppViewTextInput,
    U2fAppViewDialog,
} U2fAppView;

typedef enum {
    U2fResetModePasskeys = 0,
    U2fResetModeLegacyKey = 1,
} U2fResetMode;

#define U2F_PROMPT_FLAG_APPROVE    (1U << 0)
#define U2F_PROMPT_FLAG_DENY       (1U << 1)
#define U2F_PASSKEY_SEARCH_MAX_LEN 32U

struct U2fApp {
    Gui* gui;
    ViewDispatcher* view_dispatcher;
    SceneManager* scene_manager;
    NotificationApp* notifications;
    Widget* widget;
    Submenu* submenu;
    TextInput* text_input;
    DialogEx* dialog;
    FuriTimer* timer;
    Ctaphid* ctaphid;
    U2fView* u2f_view;
    U2fData* u2f_instance;
    Fido2Engine* fido2_engine;

    U2fCustomEvent event_cur;
    bool u2f_ready;
    U2fAppError error;
    bool usb_connected;

    /* FIDO2 prompt synchronization */
    FuriEventFlag* prompt_flags;
    bool fido2_prompt_active;
    Fido2PromptType fido2_prompt_type;
    char fido2_prompt_rp[48];
    char fido2_prompt_account[48];
    uint8_t uv_prompt_retries;
    bool uv_prompt_retry_warning;
    char uv_prompt_seq[16];

    /* UI sub-scene state */
    uint16_t selected_passkey;
    char passkey_search_query[U2F_PASSKEY_SEARCH_MAX_LEN];
    char passkey_search_input[U2F_PASSKEY_SEARCH_MAX_LEN];
    char pin_input_buf[68];
    char pin_confirm_buf[68];
    char pin_header_buf[32];
    uint8_t pin_stage;
    bool pending_always_uv;
    bool management_unlocked;
    U2fScene pin_gate_target;
    U2fResetMode reset_mode;
    uint8_t reset_confirm_step;
};
