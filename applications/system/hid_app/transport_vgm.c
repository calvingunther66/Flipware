#include "hid.h"
#include <coproc/coproc_hid.h>

#ifndef HID_TRANSPORT_VGM
#error "HID_TRANSPORT_VGM must be defined"
#endif

void hid_hal_keyboard_press(Hid* instance, uint16_t event) {
    furi_assert(instance);
    coproc_hid_key(instance->coproc, event, true);
}

void hid_hal_keyboard_release(Hid* instance, uint16_t event) {
    furi_assert(instance);
    coproc_hid_key(instance->coproc, event, false);
}

void hid_hal_keyboard_release_all(Hid* instance) {
    furi_assert(instance);
    coproc_hid_release_all(instance->coproc);
}

void hid_hal_consumer_key_press(Hid* instance, uint16_t event) {
    furi_assert(instance);
    coproc_hid_consumer(instance->coproc, event, true);
}

void hid_hal_consumer_key_release(Hid* instance, uint16_t event) {
    furi_assert(instance);
    coproc_hid_consumer(instance->coproc, event, false);
}

void hid_hal_consumer_key_release_all(Hid* instance) {
    furi_assert(instance);
    coproc_hid_release_all(instance->coproc);
}

void hid_hal_mouse_move(Hid* instance, int8_t dx, int8_t dy) {
    furi_assert(instance);
    coproc_hid_mouse_move(instance->coproc, dx, dy);
}

void hid_hal_mouse_scroll(Hid* instance, int8_t delta) {
    furi_assert(instance);
    coproc_hid_mouse_scroll(instance->coproc, delta);
}

void hid_hal_mouse_press(Hid* instance, uint16_t event) {
    furi_assert(instance);
    coproc_hid_mouse_button(instance->coproc, event, true);
}

void hid_hal_mouse_release(Hid* instance, uint16_t event) {
    furi_assert(instance);
    coproc_hid_mouse_button(instance->coproc, event, false);
}

void hid_hal_mouse_release_all(Hid* instance) {
    furi_assert(instance);
    coproc_hid_mouse_button(
        instance->coproc, HID_MOUSE_BTN_LEFT | HID_MOUSE_BTN_RIGHT | HID_MOUSE_BTN_WHEEL, false);
}
