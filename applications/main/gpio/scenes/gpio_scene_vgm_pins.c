#include "../gpio_app_i.h"

void gpio_scene_vgm_pins_on_enter(void* context) {
    GpioApp* app = context;
    gpio_vgm_pins_update(app->gpio_vgm_pins, app->coproc);
    view_dispatcher_switch_to_view(app->view_dispatcher, GpioAppViewVgmPins);
}

bool gpio_scene_vgm_pins_on_event(void* context, SceneManagerEvent event) {
    GpioApp* app = context;
    if(event.type != SceneManagerEventTypeTick) return false;
    gpio_vgm_pins_update(app->gpio_vgm_pins, app->coproc);
    return true;
}

void gpio_scene_vgm_pins_on_exit(void* context) {
    GpioApp* app = context;
    gpio_vgm_pins_reset(app->gpio_vgm_pins, app->coproc);
}
