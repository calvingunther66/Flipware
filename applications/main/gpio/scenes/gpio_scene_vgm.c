#include "../gpio_app_i.h"

typedef enum {
    GpioVgmItemFirmware,
    GpioVgmItemPins,
    GpioVgmItemI2c,
} GpioVgmItem;

// SDA; SCL is the next pin
const uint8_t gpio_vgm_i2c_pairs[] = {16, 22, 24, 26, 28};

void gpio_scene_vgm_link(GpioApp* app, bool on) {
    if(on == (app->coproc != NULL)) return;
    if(on) {
        app->coproc = furi_record_open(RECORD_COPROC);
        expansion_enable(app->expansion);
    } else {
        expansion_disable(app->expansion);
        furi_record_close(RECORD_COPROC);
        app->coproc = NULL;
    }
}

static void gpio_scene_vgm_show_firmware(VariableItem* item, Coproc* coproc) {
    CoprocCapabilities caps;
    char text[16];
    if(!coproc_is_available(coproc)) {
        variable_item_set_current_value_text(item, "None");
    } else if(!coproc_get_capabilities(coproc, &caps)) {
        variable_item_set_current_value_text(item, "Stock");
    } else if(coproc_module_is_outdated(coproc)) {
        variable_item_set_current_value_text(item, "Too old");
    } else {
        snprintf(text, sizeof(text), "%u.%u.%u", caps.fw_major, caps.fw_minor, caps.fw_patch);
        variable_item_set_current_value_text(item, text);
    }
}

static void gpio_scene_vgm_show_pair(VariableItem* item) {
    GpioApp* app = variable_item_get_context(item);
    char text[16];
    app->vgm_i2c_pair = variable_item_get_current_value_index(item);
    const uint8_t sda = gpio_vgm_i2c_pairs[app->vgm_i2c_pair];
    snprintf(text, sizeof(text), "%u/%u", sda, sda + 1);
    variable_item_set_current_value_text(item, text);
}

static void gpio_scene_vgm_enter_callback(void* context, uint32_t index) {
    GpioApp* app = context;
    view_dispatcher_send_custom_event(app->view_dispatcher, index);
}

void gpio_scene_vgm_on_enter(void* context) {
    GpioApp* app = context;
    VariableItemList* list = app->var_item_list;
    variable_item_list_set_enter_callback(list, gpio_scene_vgm_enter_callback, app);

    VariableItem* item = variable_item_list_add(list, "Firmware", 1, NULL, app);
    gpio_scene_vgm_show_firmware(item, app->coproc);
    variable_item_list_add(list, "Pins", 0, NULL, app);
    item = variable_item_list_add(
        list, "I2C Scan", COUNT_OF(gpio_vgm_i2c_pairs), gpio_scene_vgm_show_pair, app);
    variable_item_set_current_value_index(item, app->vgm_i2c_pair);
    gpio_scene_vgm_show_pair(item);

    variable_item_list_set_selected_item(
        list, scene_manager_get_scene_state(app->scene_manager, GpioSceneVgm));
    view_dispatcher_switch_to_view(app->view_dispatcher, GpioAppViewVarItemList);
}

bool gpio_scene_vgm_on_event(void* context, SceneManagerEvent event) {
    GpioApp* app = context;
    if(event.type == SceneManagerEventTypeTick) {
        // The module needs a moment to connect
        gpio_scene_vgm_show_firmware(
            variable_item_list_get(app->var_item_list, GpioVgmItemFirmware), app->coproc);
        return true;
    }
    if(event.type != SceneManagerEventTypeCustom) return false;

    scene_manager_set_scene_state(app->scene_manager, GpioSceneVgm, event.event);
    CoprocCapabilities caps;
    if(event.event == GpioVgmItemFirmware || !coproc_get_capabilities(app->coproc, &caps)) {
        scene_manager_next_scene(app->scene_manager, GpioSceneVgmFirmware);
    } else if(event.event == GpioVgmItemPins) {
        scene_manager_next_scene(app->scene_manager, GpioSceneVgmPins);
    } else {
        scene_manager_next_scene(app->scene_manager, GpioSceneVgmI2c);
    }
    return true;
}

void gpio_scene_vgm_on_exit(void* context) {
    GpioApp* app = context;
    variable_item_list_reset(app->var_item_list);
}
