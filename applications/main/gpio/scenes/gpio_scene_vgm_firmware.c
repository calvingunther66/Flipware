#include "../gpio_app_i.h"

#define VGM_HOW_TO_UPDATE                                                             \
    "\n\nTo install it: get flipware-vgm .uf2 from github.com/calvingunther66/"       \
    "video-game-module (Releases), take the module off the Flipper, hold its button " \
    "while you plug it into a computer, and copy the file to the drive that appears."

void gpio_scene_vgm_firmware_on_enter(void* context) {
    GpioApp* app = context;
    CoprocCapabilities caps;
    FuriString* text = furi_string_alloc();
    if(!coproc_is_available(app->coproc)) {
        furi_string_set(
            text,
            "\e#No module found\nAttach the Video Game Module, and check that Settings > "
            "Expansion Modules has a port set. Without power from the module's USB-C port, it "
            "can take a few seconds to start.");
    } else if(!coproc_get_capabilities(app->coproc, &caps)) {
        furi_string_set(
            text,
            "\e#Stock firmware\nThe module works as a screen, but it can't take on work for "
            "the Flipper. For its pins, buses and faster files, it needs Flipware's own "
            "firmware." VGM_HOW_TO_UPDATE);
    } else {
        furi_string_printf(
            text, "\e#Flipware %u.%u.%u\n", caps.fw_major, caps.fw_minor, caps.fw_patch);
        if(coproc_module_is_outdated(app->coproc)) {
            furi_string_cat(
                text,
                "The module's firmware is older than this Flipper's, so it can't do everything. "
                "Please update it." VGM_HOW_TO_UPDATE);
        } else {
            furi_string_cat_printf(
                text,
                "The module is up to date and connected at %lu baud, protocol %u.",
                caps.baud_rate,
                caps.protocol_version);
        }
    }
    widget_add_text_scroll_element(app->widget, 2, 0, 124, 64, furi_string_get_cstr(text));
    furi_string_free(text);
    view_dispatcher_switch_to_view(app->view_dispatcher, GpioAppViewUsbUartCloseRpc);
}

bool gpio_scene_vgm_firmware_on_event(void* context, SceneManagerEvent event) {
    UNUSED(context);
    UNUSED(event);
    return false;
}

void gpio_scene_vgm_firmware_on_exit(void* context) {
    GpioApp* app = context;
    widget_reset(app->widget);
}
