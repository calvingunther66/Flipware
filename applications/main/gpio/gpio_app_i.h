#pragma once

#include "gpio_app.h"
#include "gpio_items.h"
#include "scenes/gpio_scene.h"
#include "gpio_custom_event.h"
#include "usb_uart_bridge.h"
#include <power/power_service/power.h>

#include <gui/gui.h>
#include <gui/view_dispatcher.h>
#include <gui/scene_manager.h>
#include <gui/modules/submenu.h>
#include <notification/notification_messages.h>
#include <gui/modules/variable_item_list.h>
#include <gui/modules/widget.h>
#include <gui/modules/dialog_ex.h>
#include "views/gpio_test.h"
#include "views/gpio_usb_uart.h"
#include "views/gpio_i2c_scanner.h"
#include "views/gpio_i2c_sfp.h"
#include "views/gpio_vgm_pins.h"
#include <assets_icons.h>
#include <expansion/expansion.h>
#include <coproc/coproc.h>

struct GpioApp {
    Expansion* expansion;
    Gui* gui;
    NotificationApp* notifications;
    ViewDispatcher* view_dispatcher;
    SceneManager* scene_manager;
    Widget* widget;
    DialogEx* dialog;
    Power* power;

    VariableItemList* var_item_list;
    VariableItem* var_item_flow;
    GpioTest* gpio_test;
    GpioUsbUart* gpio_usb_uart;
    GPIOItems* gpio_items;
    UsbUartBridge* usb_uart_bridge;
    GpioI2CScanner* gpio_i2c_scanner;
    GpioI2CSfp* gpio_i2c_sfp;
    UsbUartConfig* usb_uart_cfg;
    GpioVgmPins* gpio_vgm_pins;

    // The Video Game Module's screens need the expansion port, which is off in
    // the rest of the app: they leave the coprocessor record open meanwhile
    Coproc* coproc;
    uint8_t vgm_i2c_pair;
};

typedef enum {
    GpioAppViewVarItemList,
    GpioAppViewGpioTest,
    GpioAppViewUsbUart,
    GpioAppViewUsbUartCfg,
    GpioAppViewUsbUartCloseRpc,
    GpioAppViewExitConfirm,
    GpioAppViewI2CScanner,
    GpioAppViewI2CSfp,
    GpioAppViewVgmPins,
} GpioAppView;

void gpio_scene_usb_uart_disable(GpioApp* app);

/** Turns the expansion port on, for the Video Game Module's screens, and off. */
void gpio_scene_vgm_link(GpioApp* app, bool on);
