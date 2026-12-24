/** @file ibutton_extra_plugin.h
 *
 * ABI between the iButton app and the Extra Actions plugin (ibutton_extra.fal).
 *
 * Extra actions are loaded on demand when selected from Extra Actions and unloaded
 * on scene exit so they do not occupy RAM while the main app is idle.
 */

#pragma once

#include <gui/modules/popup.h>
#include <gui/modules/widget.h>
#include <gui/view_dispatcher.h>
#include <ibutton/ibutton_worker.h>

#ifdef __cplusplus
extern "C" {
#endif

#define IBUTTON_EXTRA_PLUGIN_APP_ID "IButtonExtraPlugin"

/** Plugin ABI version.
 *
 * Bump whenever the layout of iButtonExtraEraseContext, iButtonExtraEraseAction,
 * or iButtonExtraPlugin changes so stale .fal files on the SD card fail safely
 * instead of dereferencing incompatible pointers.
 */
#define IBUTTON_EXTRA_PLUGIN_API_VERSION 1

typedef enum {
    iButtonExtraNotifyWaiting,
    iButtonExtraNotifyDetecting,
    iButtonExtraNotifyErasing,
    iButtonExtraNotifySuccess,
    iButtonExtraNotifyAlreadyWritable,
    iButtonExtraNotifyFailure,
    iButtonExtraNotifyStop,
} iButtonExtraNotify;

typedef void (*iButtonExtraNotifyCallback)(void* app_context, iButtonExtraNotify notify);

typedef struct {
    ViewDispatcher* view_dispatcher;
    Widget* widget;
    Popup* popup;
    uint32_t view_widget;
    uint32_t view_popup;
    ButtonCallback widget_cb;
    iButtonExtraNotifyCallback notify;
    void* app_context;
} iButtonExtraEraseContext;

typedef struct {
    /** Set up the initial waiting UI and notifications. */
    void (*on_enter)(const iButtonExtraEraseContext* ctx);

    /** Update the UI and notifications for a worker erase status change. */
    void (*on_result)(const iButtonExtraEraseContext* ctx, iButtonWorkerEraseResult result);

    /** Clean up plugin-side state before the app stops the worker and unloads the plugin. */
    void (*on_exit)(const iButtonExtraEraseContext* ctx);
} iButtonExtraEraseAction;

typedef struct {
    const iButtonExtraEraseAction* erase_tm01x;
} iButtonExtraPlugin;

#ifdef __cplusplus
}
#endif
