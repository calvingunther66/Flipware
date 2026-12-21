#pragma once
#define RECORD_GUI "gui"
typedef struct Gui Gui;
typedef struct ViewPort ViewPort;
typedef enum {
    GuiLayerFullscreen = 0
} GuiLayer;
void gui_add_view_port(Gui* gui, ViewPort* vp, GuiLayer layer);
void gui_remove_view_port(Gui* gui, ViewPort* vp);
void gui_view_port_send_to_front(Gui* gui, ViewPort* vp);
