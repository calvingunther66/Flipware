#include "../gpio_app_i.h"
#include <coproc/coproc_bus.h>

extern const uint8_t gpio_vgm_i2c_pairs[];

static void gpio_scene_vgm_i2c_scan(GpioApp* app) {
    const uint8_t sda = gpio_vgm_i2c_pairs[app->vgm_i2c_pair];
    FuriString* text = furi_string_alloc();
    uint8_t* found = malloc(112);
    size_t count = 112;
    uint8_t bus;
    CoprocBusStatus status = coproc_bus_i2c_open(app->coproc, sda, sda + 1, 100000, &bus, NULL);
    if(status == CoprocBusStatusOk) {
        status = coproc_bus_i2c_scan(app->coproc, bus, found, &count);
        coproc_bus_release(app->coproc, sda);
    }

    if(status != CoprocBusStatusOk) {
        furi_string_printf(
            text, "\e#No scan\nThe module says: %s.", coproc_bus_status_text(status));
    } else if(!count) {
        furi_string_printf(
            text,
            "\e#Nothing found\nSDA goes to pin %u and SCL to pin %u of the module. The device "
            "needs power, and long wires need pull-up resistors to 3.3 V.",
            sda,
            sda + 1);
    } else {
        furi_string_printf(text, "\e#Found: %zu\n", count);
        for(size_t i = 0; i < count; i++) {
            furi_string_cat_printf(text, "0x%02X  ", found[i]);
        }
    }
    free(found);

    widget_reset(app->widget);
    widget_add_text_scroll_element(app->widget, 2, 0, 124, 64, furi_string_get_cstr(text));
    furi_string_free(text);
}

void gpio_scene_vgm_i2c_on_enter(void* context) {
    GpioApp* app = context;
    gpio_scene_vgm_i2c_scan(app);
    view_dispatcher_switch_to_view(app->view_dispatcher, GpioAppViewUsbUartCloseRpc);
}

bool gpio_scene_vgm_i2c_on_event(void* context, SceneManagerEvent event) {
    UNUSED(context);
    UNUSED(event);
    return false;
}

void gpio_scene_vgm_i2c_on_exit(void* context) {
    GpioApp* app = context;
    widget_reset(app->widget);
}
