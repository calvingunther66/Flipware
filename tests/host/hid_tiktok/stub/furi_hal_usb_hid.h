#pragma once

enum HidMouseButtons {
    HID_MOUSE_BTN_LEFT = (1 << 0),
    HID_MOUSE_BTN_RIGHT = (1 << 1),
    HID_MOUSE_BTN_WHEEL = (1 << 2),
};

#define HID_CONSUMER_VOLUME_INCREMENT 0x00E9
#define HID_CONSUMER_VOLUME_DECREMENT 0x00EA
