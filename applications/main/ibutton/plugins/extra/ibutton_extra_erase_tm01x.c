#include "ibutton_extra_plugin.h"

#include <assets_icons.h>
#include <flipper_application/flipper_application.h>

static void ibutton_extra_erase_show_waiting(const iButtonExtraEraseContext* ctx) {
    Popup* popup = ctx->popup;

    popup_reset(popup);
    popup_set_icon(popup, 0, 10, &I_DolphinWait_59x54);
    popup_set_header(popup, "Erase TM01x", 95, 22, AlignCenter, AlignBottom);
    popup_set_text(popup, "Touch TM01x\nkey to pins", 95, 26, AlignCenter, AlignTop);

    ctx->notify(ctx->app_context, iButtonExtraNotifyWaiting);
    view_dispatcher_switch_to_view(ctx->view_dispatcher, ctx->view_popup);
}

static void ibutton_extra_erase_show_progress(
    const iButtonExtraEraseContext* ctx,
    const char* header,
    const char* text,
    iButtonExtraNotify notify) {
    Widget* widget = ctx->widget;

    widget_reset(widget);
    widget_add_icon_element(widget, 3, 10, &I_iButtonKey_49x44);
    widget_add_string_multiline_element(
        widget, 88, 10, AlignCenter, AlignTop, FontPrimary, header);
    widget_add_text_box_element(widget, 52, 24, 75, 40, AlignCenter, AlignTop, text, true);

    ctx->notify(ctx->app_context, notify);
    view_dispatcher_switch_to_view(ctx->view_dispatcher, ctx->view_widget);
}

static void ibutton_extra_erase_show_status(
    const iButtonExtraEraseContext* ctx,
    const char* header,
    const char* text,
    bool with_retry,
    iButtonExtraNotify notify) {
    Widget* widget = ctx->widget;

    widget_reset(widget);
    widget_add_string_element(widget, 64, 4, AlignCenter, AlignTop, FontPrimary, header);
    widget_add_text_box_element(
        widget, 0, 20, 128, with_retry ? 30 : 44, AlignCenter, AlignTop, text, false);

    if(with_retry && ctx->widget_cb) {
        widget_add_button_element(
            widget, GuiButtonTypeCenter, "Retry", ctx->widget_cb, ctx->app_context);
    }

    ctx->notify(ctx->app_context, notify);
    view_dispatcher_switch_to_view(ctx->view_dispatcher, ctx->view_widget);
}

static void ibutton_extra_erase_tm01x_on_enter(const iButtonExtraEraseContext* ctx) {
    ibutton_extra_erase_show_waiting(ctx);
}

static void ibutton_extra_erase_tm01x_on_result(
    const iButtonExtraEraseContext* ctx,
    iButtonWorkerEraseResult result) {
    switch(result) {
    case iButtonWorkerEraseWaiting:
        ibutton_extra_erase_show_waiting(ctx);
        break;
    case iButtonWorkerEraseDetecting:
        ibutton_extra_erase_show_progress(
            ctx, "Detecting...", "Checking key\nmode...", iButtonExtraNotifyDetecting);
        break;
    case iButtonWorkerEraseErasing:
        ibutton_extra_erase_show_progress(
            ctx, "Erasing...", "Unlocking\nTM01x blank", iButtonExtraNotifyErasing);
        break;
    case iButtonWorkerEraseSuccess:
        ibutton_extra_erase_show_status(
            ctx,
            "TM01x Erased!",
            "Blank unlocked to\nDallas 1-Wire mode",
            true,
            iButtonExtraNotifySuccess);
        break;
    case iButtonWorkerEraseAlreadyWritable:
        ibutton_extra_erase_show_status(
            ctx,
            "Already Writable",
            "Key already answers\nDallas 1-Wire (0x33)",
            false,
            iButtonExtraNotifyAlreadyWritable);
        break;
    case iButtonWorkerEraseFailure:
        ibutton_extra_erase_show_status(
            ctx,
            "Erase Failed",
            "Could not unlock.\nCheck contact or\nblank type",
            false,
            iButtonExtraNotifyFailure);
        break;
    }
}

static void ibutton_extra_erase_tm01x_on_exit(const iButtonExtraEraseContext* ctx) {
    ctx->notify(ctx->app_context, iButtonExtraNotifyStop);
}

static const iButtonExtraEraseAction ibutton_extra_erase_tm01x_action = {
    .on_enter = ibutton_extra_erase_tm01x_on_enter,
    .on_result = ibutton_extra_erase_tm01x_on_result,
    .on_exit = ibutton_extra_erase_tm01x_on_exit,
};

static const iButtonExtraPlugin ibutton_extra_plugin = {
    .erase_tm01x = &ibutton_extra_erase_tm01x_action,
};

static const FlipperAppPluginDescriptor ibutton_extra_plugin_descriptor = {
    .appid = IBUTTON_EXTRA_PLUGIN_APP_ID,
    .ep_api_version = IBUTTON_EXTRA_PLUGIN_API_VERSION,
    .entry_point = &ibutton_extra_plugin,
};

const FlipperAppPluginDescriptor* ibutton_extra_plugin_ep(void) {
    return &ibutton_extra_plugin_descriptor;
}
