#pragma once
#include <gui.pb.h>

typedef enum {
    PB_CommandStatus_OK = 0,
    PB_CommandStatus_ERROR = 1,
    PB_CommandStatus_ERROR_INVALID_PARAMETERS = 15,
    PB_CommandStatus_ERROR_VIRTUAL_DISPLAY_ALREADY_STARTED = 60,
    PB_CommandStatus_ERROR_VIRTUAL_DISPLAY_NOT_STARTED = 61,
} PB_CommandStatus;

enum {
    PB_Main_gui_start_screen_stream_request_tag = 20,
    PB_Main_gui_stop_screen_stream_request_tag = 21,
    PB_Main_gui_screen_frame_tag = 22,
    PB_Main_gui_send_input_event_request_tag = 23,
    PB_Main_gui_start_virtual_display_request_tag = 26,
    PB_Main_gui_stop_virtual_display_request_tag = 27,
    PB_Main_gui_send_ascii_event_request_tag = 65,
};

typedef struct {
    uint32_t command_id;
    PB_CommandStatus command_status;
    bool has_next;
    pb_size_t which_content;
    union {
        PB_Gui_ScreenFrame gui_screen_frame;
        PB_Gui_SendInputEventRequest gui_send_input_event_request;
        PB_Gui_SendAsciiEventRequest gui_send_ascii_event_request;
        PB_Gui_StartVirtualDisplayRequest gui_start_virtual_display_request;
    } content;
} PB_Main;

extern const pb_msgdesc_t PB_Main_msg;
