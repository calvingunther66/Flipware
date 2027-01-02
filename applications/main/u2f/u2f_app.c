#include "u2f_app_i.h"

#include "ctap1/u2f_data.h"
#include <furi.h>
#include <furi_hal.h>
#include <expansion/expansion.h>
#include <storage/storage.h>
#include <string.h>

static bool u2f_app_custom_event_callback(void* context, uint32_t event) {
    furi_assert(context);
    U2fApp* app = context;
    return scene_manager_handle_custom_event(app->scene_manager, event);
}

static bool u2f_app_back_event_callback(void* context) {
    furi_assert(context);
    U2fApp* app = context;
    return scene_manager_handle_back_event(app->scene_manager);
}

static void u2f_app_tick_event_callback(void* context) {
    furi_assert(context);
    U2fApp* app = context;
    scene_manager_handle_tick_event(app->scene_manager);
}

static void u2f_app_event_callback(U2fNotifyEvent evt, void* context) {
    furi_assert(context);
    U2fApp* app = context;
    if(evt == U2fNotifyRegister)
        view_dispatcher_send_custom_event(app->view_dispatcher, U2fCustomEventRegister);
    else if(evt == U2fNotifyAuth)
        view_dispatcher_send_custom_event(app->view_dispatcher, U2fCustomEventAuth);
    else if(evt == U2fNotifyAuthSuccess)
        view_dispatcher_send_custom_event(app->view_dispatcher, U2fCustomEventAuthSuccess);
    else if(evt == U2fNotifyWink)
        view_dispatcher_send_custom_event(app->view_dispatcher, U2fCustomEventWink);
    else if(evt == U2fNotifyConnect)
        view_dispatcher_send_custom_event(app->view_dispatcher, U2fCustomEventConnect);
    else if(evt == U2fNotifyDisconnect) {
        app->management_unlocked = false;
        view_dispatcher_send_custom_event(app->view_dispatcher, U2fCustomEventDisconnect);
    } else if(evt == U2fNotifyError)
        view_dispatcher_send_custom_event(app->view_dispatcher, U2fCustomEventDataError);
    else if(evt == U2fNotifyLocked)
        view_dispatcher_send_custom_event(app->view_dispatcher, U2fCustomEventFido2Locked);
}

static Fido2ApprovalResult fido2_app_approval_cb(
    Fido2PromptType type,
    const char* rp_id,
    const char* account,
    void* context) {
    U2fApp* app = context;
    if(!app || !app->prompt_flags) return Fido2ApprovalDenied;

    app->fido2_prompt_type = type;
    memset(app->fido2_prompt_rp, 0, sizeof(app->fido2_prompt_rp));
    memset(app->fido2_prompt_account, 0, sizeof(app->fido2_prompt_account));
    if(rp_id) strncpy(app->fido2_prompt_rp, rp_id, sizeof(app->fido2_prompt_rp) - 1);
    if(account) strncpy(app->fido2_prompt_account, account, sizeof(app->fido2_prompt_account) - 1);

    furi_event_flag_clear(app->prompt_flags, U2F_PROMPT_FLAG_APPROVE | U2F_PROMPT_FLAG_DENY);
    app->fido2_prompt_active = true;
    view_dispatcher_send_custom_event(app->view_dispatcher, U2fCustomEventFido2Prompt);

    uint32_t start = furi_get_tick();
    uint32_t timeout_ticks = furi_ms_to_ticks(FIDO2_APPROVAL_TIMEOUT_MS);
    uint32_t step_ticks = furi_ms_to_ticks(100);
    Fido2ApprovalResult res = Fido2ApprovalTimeout;

    while((furi_get_tick() - start) < timeout_ticks) {
        uint32_t flags = furi_event_flag_wait(
            app->prompt_flags,
            U2F_PROMPT_FLAG_APPROVE | U2F_PROMPT_FLAG_DENY,
            FuriFlagWaitAny,
            step_ticks);
        if(!(flags & FuriFlagError)) {
            if(flags & U2F_PROMPT_FLAG_APPROVE) {
                res = Fido2ApprovalApproved;
                break;
            }
            if(flags & U2F_PROMPT_FLAG_DENY) {
                res = Fido2ApprovalDenied;
                break;
            }
        }
        if(app->ctaphid &&
           ctaphid_poll_cancel_and_keepalive(app->ctaphid, CtaphidKeepaliveUpNeeded)) {
            res = Fido2ApprovalCanceled;
            break;
        }
    }

    app->fido2_prompt_active = false;
    view_dispatcher_send_custom_event(app->view_dispatcher, U2fCustomEventFido2PromptEnd);
    return res;
}

static Fido2ApprovalResult fido2_app_uv_input_cb(
    const char* rp_id,
    uint8_t retries_left,
    bool retry_warning,
    char* out_seq,
    size_t out_seq_cap,
    void* context) {
    U2fApp* app = context;
    if(!app || !app->prompt_flags || !out_seq || out_seq_cap == 0) return Fido2ApprovalDenied;

    memset(app->fido2_prompt_rp, 0, sizeof(app->fido2_prompt_rp));
    if(rp_id) strncpy(app->fido2_prompt_rp, rp_id, sizeof(app->fido2_prompt_rp) - 1);
    app->uv_prompt_retries = retries_left;
    app->uv_prompt_retry_warning = retry_warning;
    memset(app->uv_prompt_seq, 0, sizeof(app->uv_prompt_seq));

    furi_event_flag_clear(app->prompt_flags, U2F_PROMPT_FLAG_APPROVE | U2F_PROMPT_FLAG_DENY);
    app->fido2_prompt_active = true;
    view_dispatcher_send_custom_event(app->view_dispatcher, U2fCustomEventFido2UvPrompt);

    uint32_t start = furi_get_tick();
    uint32_t timeout_ticks = furi_ms_to_ticks(FIDO2_APPROVAL_TIMEOUT_MS);
    uint32_t step_ticks = furi_ms_to_ticks(100);
    Fido2ApprovalResult res = Fido2ApprovalTimeout;

    while((furi_get_tick() - start) < timeout_ticks) {
        uint32_t flags = furi_event_flag_wait(
            app->prompt_flags,
            U2F_PROMPT_FLAG_APPROVE | U2F_PROMPT_FLAG_DENY,
            FuriFlagWaitAny,
            step_ticks);
        if(!(flags & FuriFlagError)) {
            if(flags & U2F_PROMPT_FLAG_APPROVE) {
                memset(out_seq, 0, out_seq_cap);
                strncpy(out_seq, app->uv_prompt_seq, out_seq_cap - 1);
                memset(app->uv_prompt_seq, 0, sizeof(app->uv_prompt_seq));
                res = Fido2ApprovalApproved;
                break;
            }
            if(flags & U2F_PROMPT_FLAG_DENY) {
                res = Fido2ApprovalDenied;
                break;
            }
        }
        if(app->ctaphid &&
           ctaphid_poll_cancel_and_keepalive(app->ctaphid, CtaphidKeepaliveUpNeeded)) {
            res = Fido2ApprovalCanceled;
            break;
        }
    }

    app->fido2_prompt_active = false;
    view_dispatcher_send_custom_event(app->view_dispatcher, U2fCustomEventFido2PromptEnd);
    return res;
}

static uint32_t fido2_app_counter_next_cb(void* context) {
    U2fApp* app = context;
    return (app && app->u2f_instance) ? u2f_counter_next(app->u2f_instance) : 0;
}

static bool fido2_app_legacy_derive_cb(
    const uint8_t* handle,
    size_t handle_len,
    const uint8_t app_id_hash[32],
    uint8_t out_priv_key[32],
    void* context) {
    U2fApp* app = context;
    return (app && app->u2f_instance) ?
               u2f_legacy_verify_and_derive(
                   app->u2f_instance, handle, handle_len, app_id_hash, out_priv_key) :
               false;
}

static void fido2_app_notify_success_cb(void* context) {
    U2fApp* app = context;
    if(app && app->view_dispatcher) {
        view_dispatcher_send_custom_event(app->view_dispatcher, U2fCustomEventFido2Success);
    }
}

static uint32_t fido2_app_now_ms_cb(void* context) {
    UNUSED(context);
    return furi_get_tick() * 1000U / furi_kernel_get_tick_frequency();
}

static bool fido2_app_is_locked_cb(void* context) {
    UNUSED(context);
    return furi_hal_rtc_is_flag_set(FuriHalRtcFlagLock);
}

static void fido2_app_locked_notify_cb(void* context) {
    U2fApp* app = context;
    if(app && app->view_dispatcher) {
        view_dispatcher_send_custom_event(app->view_dispatcher, U2fCustomEventFido2Locked);
    }
}

U2fApp* u2f_app_alloc(void) {
    U2fApp* app = malloc(sizeof(U2fApp));
    memset(app, 0, sizeof(U2fApp));

    app->gui = furi_record_open(RECORD_GUI);
    app->notifications = furi_record_open(RECORD_NOTIFICATION);
    app->prompt_flags = furi_event_flag_alloc();

    app->view_dispatcher = view_dispatcher_alloc();
    app->scene_manager = scene_manager_alloc(&u2f_scene_handlers, app);
    view_dispatcher_set_event_callback_context(app->view_dispatcher, app);
    view_dispatcher_set_tick_event_callback(
        app->view_dispatcher, u2f_app_tick_event_callback, 500);

    view_dispatcher_set_custom_event_callback(app->view_dispatcher, u2f_app_custom_event_callback);
    view_dispatcher_set_navigation_event_callback(
        app->view_dispatcher, u2f_app_back_event_callback);

    view_dispatcher_attach_to_gui(app->view_dispatcher, app->gui, ViewDispatcherTypeFullscreen);

    app->widget = widget_alloc();
    view_dispatcher_add_view(app->view_dispatcher, U2fAppViewWidget, widget_get_view(app->widget));

    app->submenu = submenu_alloc();
    view_dispatcher_add_view(
        app->view_dispatcher, U2fAppViewSubmenu, submenu_get_view(app->submenu));

    app->text_input = text_input_alloc();
    view_dispatcher_add_view(
        app->view_dispatcher, U2fAppViewTextInput, text_input_get_view(app->text_input));

    app->dialog = dialog_ex_alloc();
    view_dispatcher_add_view(
        app->view_dispatcher, U2fAppViewDialog, dialog_ex_get_view(app->dialog));

    app->u2f_view = u2f_view_alloc();
    view_dispatcher_add_view(
        app->view_dispatcher, U2fAppViewMain, u2f_view_get_view(app->u2f_view));

    furi_hal_usb_unlock();
    if(u2f_data_check(true)) {
        app->u2f_instance = u2f_alloc();
        app->u2f_ready = u2f_init(app->u2f_instance);
        if(app->u2f_ready) {
            u2f_set_event_callback(app->u2f_instance, u2f_app_event_callback, app);
            app->fido2_engine = malloc(sizeof(Fido2Engine));
            if(fido2_engine_init(
                   app->fido2_engine,
                   FIDO2_PASSKEYS_DIR,
                   fido2_app_approval_cb,
                   fido2_app_counter_next_cb,
                   fido2_app_legacy_derive_cb,
                   fido2_app_notify_success_cb,
                   fido2_app_now_ms_cb,
                   app)) {
                fido2_engine_set_lock_callbacks(
                    app->fido2_engine, fido2_app_is_locked_cb, fido2_app_locked_notify_cb);
                fido2_engine_set_uv_callback(app->fido2_engine, fido2_app_uv_input_cb);
                app->ctaphid = ctaphid_start(app->u2f_instance, app->fido2_engine);
            } else {
                free(app->fido2_engine);
                app->fido2_engine = NULL;
                app->u2f_ready = false;
                u2f_free(app->u2f_instance);
                app->u2f_instance = NULL;
            }
        } else {
            u2f_free(app->u2f_instance);
            app->u2f_instance = NULL;
        }
        if(app->fido2_engine && fido2_engine_is_rollback_detected(app->fido2_engine)) {
            app->error = U2fAppErrorRollback;
            scene_manager_next_scene(app->scene_manager, U2fSceneError);
        } else {
            scene_manager_next_scene(app->scene_manager, U2fSceneMain);
        }
    } else {
        app->error = U2fAppErrorNoFiles;
        scene_manager_next_scene(app->scene_manager, U2fSceneError);
    }

    return app;
}

void u2f_app_free(U2fApp* app) {
    furi_assert(app);

    app->management_unlocked = false;
    memset(app->pin_input_buf, 0, sizeof(app->pin_input_buf));
    memset(app->pin_confirm_buf, 0, sizeof(app->pin_confirm_buf));

    if(app->ctaphid) {
        ctaphid_stop(app->ctaphid);
        app->ctaphid = NULL;
    }
    if(app->fido2_engine) {
        fido2_engine_deinit(app->fido2_engine);
        free(app->fido2_engine);
        app->fido2_engine = NULL;
    }
    if(app->u2f_instance) {
        u2f_free(app->u2f_instance);
        app->u2f_instance = NULL;
    }

    view_dispatcher_remove_view(app->view_dispatcher, U2fAppViewMain);
    u2f_view_free(app->u2f_view);

    view_dispatcher_remove_view(app->view_dispatcher, U2fAppViewDialog);
    dialog_ex_free(app->dialog);

    view_dispatcher_remove_view(app->view_dispatcher, U2fAppViewTextInput);
    text_input_free(app->text_input);

    view_dispatcher_remove_view(app->view_dispatcher, U2fAppViewSubmenu);
    submenu_free(app->submenu);

    view_dispatcher_remove_view(app->view_dispatcher, U2fAppViewWidget);
    widget_free(app->widget);

    view_dispatcher_free(app->view_dispatcher);
    scene_manager_free(app->scene_manager);

    furi_event_flag_free(app->prompt_flags);
    furi_record_close(RECORD_GUI);
    furi_record_close(RECORD_NOTIFICATION);

    free(app);
}

int32_t u2f_app(void* p) {
    UNUSED(p);

    // The app takes 92 KB. With the link to a VGM and its RPC session in memory as well, there is
    // not enough left to start, and the Flipper reboots
    Expansion* expansion = furi_record_open(RECORD_EXPANSION);
    expansion_disable(expansion);

    U2fApp* u2f_app = u2f_app_alloc();

    view_dispatcher_run(u2f_app->view_dispatcher);

    u2f_app_free(u2f_app);

    expansion_enable(expansion);
    furi_record_close(RECORD_EXPANSION);

    return 0;
}
