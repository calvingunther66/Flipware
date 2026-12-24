#include "../ibutton_i.h"
#include "../plugins/extra/ibutton_extra_plugin.h"

#include <flipper_application/plugins/plugin_manager.h>
#include <loader/firmware_api/firmware_api.h>

#define TAG "IButtonExtra"

#define IBUTTON_EXTRA_PLUGIN_PATH APP_ASSETS_PATH("plugins/ibutton_extra.fal")

// The Erase TM01x UI lives in the plugin, so it is only in RAM while this scene is active.
static PluginManager* extra_plugin_manager;
static const iButtonExtraPlugin* extra_plugin;

static bool ibutton_scene_erase_result_to_event(
    iButtonWorkerEraseResult result,
    iButtonCustomEvent* event) {
    switch(result) {
    case iButtonWorkerEraseWaiting:
        *event = iButtonCustomEventWorkerEraseWaiting;
        return true;
    case iButtonWorkerEraseDetecting:
        *event = iButtonCustomEventWorkerEraseDetecting;
        return true;
    case iButtonWorkerEraseErasing:
        *event = iButtonCustomEventWorkerEraseErasing;
        return true;
    case iButtonWorkerEraseSuccess:
        *event = iButtonCustomEventWorkerEraseSuccess;
        return true;
    case iButtonWorkerEraseAlreadyWritable:
        *event = iButtonCustomEventWorkerEraseAlreadyWritable;
        return true;
    case iButtonWorkerEraseFailure:
        *event = iButtonCustomEventWorkerEraseFailure;
        return true;
    }

    FURI_LOG_E(TAG, "Unhandled erase result %d", result);
    return false;
}

static bool ibutton_scene_event_to_erase_result(uint32_t event, iButtonWorkerEraseResult* result) {
    switch(event) {
    case iButtonCustomEventWorkerEraseWaiting:
        *result = iButtonWorkerEraseWaiting;
        return true;
    case iButtonCustomEventWorkerEraseDetecting:
        *result = iButtonWorkerEraseDetecting;
        return true;
    case iButtonCustomEventWorkerEraseErasing:
        *result = iButtonWorkerEraseErasing;
        return true;
    case iButtonCustomEventWorkerEraseSuccess:
        *result = iButtonWorkerEraseSuccess;
        return true;
    case iButtonCustomEventWorkerEraseAlreadyWritable:
        *result = iButtonWorkerEraseAlreadyWritable;
        return true;
    case iButtonCustomEventWorkerEraseFailure:
        *result = iButtonWorkerEraseFailure;
        return true;
    default:
        return false;
    }
}

// Lives in the main app image so the worker thread never holds a callback pointer into
// the dynamically loaded .fal plugin during async stop/unload.
static void
    ibutton_scene_extra_actions_erase_worker_callback(void* context, iButtonWorkerEraseResult res) {
    iButton* ibutton = context;
    iButtonCustomEvent event;
    if(ibutton_scene_erase_result_to_event(res, &event)) {
        view_dispatcher_send_custom_event(ibutton->view_dispatcher, event);
    }
}

static void ibutton_scene_extra_actions_notify(void* app_context, iButtonExtraNotify notify) {
    iButton* ibutton = app_context;

    switch(notify) {
    case iButtonExtraNotifyWaiting:
        ibutton_notification_message(ibutton, iButtonNotificationMessageRedOff);
        ibutton_notification_message(ibutton, iButtonNotificationMessageGreenOff);
        ibutton_notification_message(ibutton, iButtonNotificationMessageReadStart);
        break;
    case iButtonExtraNotifyDetecting:
        ibutton_notification_message(ibutton, iButtonNotificationMessageYellowBlink);
        break;
    case iButtonExtraNotifyErasing:
        ibutton_notification_message(ibutton, iButtonNotificationMessageEmulateStart);
        break;
    case iButtonExtraNotifySuccess:
        ibutton_notification_message(ibutton, iButtonNotificationMessageBlinkStop);
        ibutton_notification_message(ibutton, iButtonNotificationMessageSuccess);
        ibutton_notification_message(ibutton, iButtonNotificationMessageGreenOn);
        break;
    case iButtonExtraNotifyAlreadyWritable:
        ibutton_notification_message(ibutton, iButtonNotificationMessageBlinkStop);
        ibutton_notification_message(ibutton, iButtonNotificationMessageYellowBlink);
        break;
    case iButtonExtraNotifyFailure:
        ibutton_notification_message(ibutton, iButtonNotificationMessageBlinkStop);
        ibutton_notification_message(ibutton, iButtonNotificationMessageError);
        ibutton_notification_message(ibutton, iButtonNotificationMessageRedOn);
        break;
    case iButtonExtraNotifyStop:
        ibutton_notification_message(ibutton, iButtonNotificationMessageRedOff);
        ibutton_notification_message(ibutton, iButtonNotificationMessageGreenOff);
        ibutton_notification_message(ibutton, iButtonNotificationMessageBlinkStop);
        break;
    }
}

static iButtonExtraEraseContext ibutton_scene_extra_make_context(iButton* ibutton) {
    return (iButtonExtraEraseContext){
        .view_dispatcher = ibutton->view_dispatcher,
        .widget = ibutton->widget,
        .popup = ibutton->popup,
        .view_widget = iButtonViewWidget,
        .view_popup = iButtonViewPopup,
        .widget_cb = ibutton_widget_callback,
        .notify = ibutton_scene_extra_actions_notify,
        .app_context = ibutton,
    };
}

void ibutton_scene_extra_actions_erase_tm01x_on_enter(void* context) {
    iButton* ibutton = context;

    // Mapping the plugin is an SD read and the menu behind us is already gone.
    view_dispatcher_switch_to_view(ibutton->view_dispatcher, iButtonViewLoading);

    extra_plugin = NULL;
    extra_plugin_manager = plugin_manager_alloc(
        IBUTTON_EXTRA_PLUGIN_APP_ID, IBUTTON_EXTRA_PLUGIN_API_VERSION, firmware_api_interface);

    PluginManagerError error =
        plugin_manager_load_single(extra_plugin_manager, IBUTTON_EXTRA_PLUGIN_PATH);
    if(error == PluginManagerErrorNone) {
        extra_plugin = plugin_manager_get_ep(extra_plugin_manager, 0);
        if(extra_plugin && !extra_plugin->erase_tm01x) {
            FURI_LOG_E(TAG, "%s loaded but carries no erase action", IBUTTON_EXTRA_PLUGIN_PATH);
            extra_plugin = NULL;
        }
    }

    if(extra_plugin) {
        const iButtonExtraEraseContext erase_ctx = ibutton_scene_extra_make_context(ibutton);
        extra_plugin->erase_tm01x->on_enter(&erase_ctx);

        ibutton_worker_erase_set_callback(
            ibutton->worker, ibutton_scene_extra_actions_erase_worker_callback, ibutton);
        ibutton_worker_erase_start(ibutton->worker);
        return;
    }

    FURI_LOG_E(TAG, "Failed to load %s (error %d)", IBUTTON_EXTRA_PLUGIN_PATH, error);
    plugin_manager_free(extra_plugin_manager);
    extra_plugin_manager = NULL;

    popup_reset(ibutton->popup);
    popup_set_icon(ibutton->popup, 83, 22, &I_WarningDolphinFlip_45x42);
    popup_set_header(ibutton->popup, "Error", 64, 3, AlignCenter, AlignTop);
    popup_set_text(
        ibutton->popup,
        "Extra actions\nmissing.\nUpdate the\nSD resources",
        3,
        19,
        AlignLeft,
        AlignTop);
    view_dispatcher_switch_to_view(ibutton->view_dispatcher, iButtonViewPopup);
}

bool ibutton_scene_extra_actions_erase_tm01x_on_event(void* context, SceneManagerEvent event) {
    iButton* ibutton = context;
    bool consumed = false;

    if(!extra_plugin) {
        return false;
    }

    if(event.type == SceneManagerEventTypeCustom) {
        const iButtonExtraEraseContext erase_ctx = ibutton_scene_extra_make_context(ibutton);
        iButtonWorkerEraseResult result;

        if(ibutton_scene_event_to_erase_result(event.event, &result)) {
            extra_plugin->erase_tm01x->on_result(&erase_ctx, result);
            consumed = true;
        } else if(event.event == GuiButtonTypeCenter) {
            // Retry from the success screen: reset UI to waiting and restart the worker.
            extra_plugin->erase_tm01x->on_enter(&erase_ctx);
            ibutton_worker_erase_start(ibutton->worker);
            consumed = true;
        }
    }

    return consumed;
}

void ibutton_scene_extra_actions_erase_tm01x_on_exit(void* context) {
    iButton* ibutton = context;

    ibutton_worker_stop(ibutton->worker);

    if(extra_plugin) {
        const iButtonExtraEraseContext erase_ctx = ibutton_scene_extra_make_context(ibutton);
        extra_plugin->erase_tm01x->on_exit(&erase_ctx);
        extra_plugin = NULL;
    }

    widget_reset(ibutton->widget);
    popup_reset(ibutton->popup);

    ibutton_notification_message(ibutton, iButtonNotificationMessageRedOff);
    ibutton_notification_message(ibutton, iButtonNotificationMessageGreenOff);
    ibutton_notification_message(ibutton, iButtonNotificationMessageBlinkStop);

    if(extra_plugin_manager) {
        plugin_manager_free(extra_plugin_manager);
        extra_plugin_manager = NULL;
    }
}
