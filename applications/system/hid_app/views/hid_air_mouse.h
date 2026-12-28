#pragma once

#include <gui/view.h>

typedef struct Hid Hid;
typedef struct HidAirMouse HidAirMouse;

/** A pointer that follows the Flipper's movement, for the motion sensor of the
 * Video Game Module. The module only has to be attached, with any firmware. */
HidAirMouse* hid_air_mouse_alloc(Hid* hid);

void hid_air_mouse_free(HidAirMouse* hid_air_mouse);

View* hid_air_mouse_get_view(HidAirMouse* hid_air_mouse);

void hid_air_mouse_set_connected_status(HidAirMouse* hid_air_mouse, bool connected);
