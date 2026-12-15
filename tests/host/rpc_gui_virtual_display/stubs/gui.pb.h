#pragma once
#include <pb.h>

typedef enum {
    PB_Gui_InputKey_UP = 0,
    PB_Gui_InputKey_DOWN = 1,
    PB_Gui_InputKey_RIGHT = 2,
    PB_Gui_InputKey_LEFT = 3,
    PB_Gui_InputKey_OK = 4,
    PB_Gui_InputKey_BACK = 5,
} PB_Gui_InputKey;

typedef enum {
    PB_Gui_InputType_PRESS = 0,
    PB_Gui_InputType_RELEASE = 1,
    PB_Gui_InputType_SHORT = 2,
    PB_Gui_InputType_LONG = 3,
    PB_Gui_InputType_REPEAT = 4,
} PB_Gui_InputType;

typedef enum {
    PB_Gui_ScreenOrientation_HORIZONTAL = 0,
    PB_Gui_ScreenOrientation_HORIZONTAL_FLIP = 1,
    PB_Gui_ScreenOrientation_VERTICAL = 2,
    PB_Gui_ScreenOrientation_VERTICAL_FLIP = 3,
} PB_Gui_ScreenOrientation;

typedef struct {
    pb_bytes_array_t* data;
    PB_Gui_ScreenOrientation orientation;
    uint32_t fg_color;
    uint32_t bg_color;
} PB_Gui_ScreenFrame;

typedef struct {
    bool has_first_frame;
    PB_Gui_ScreenFrame first_frame;
    bool send_input;
} PB_Gui_StartVirtualDisplayRequest;

typedef struct {
    PB_Gui_InputKey key;
    PB_Gui_InputType type;
} PB_Gui_SendInputEventRequest;

typedef struct {
    uint32_t value;
} PB_Gui_SendAsciiEventRequest;
