#include "remote_view.h"

#include <furi.h>
#include <gui/elements.h>

struct RemoteView {
    View* view;
    RemoteViewCallback callback;
    void* context;
};

static void remote_view_draw(Canvas* canvas, void* model) {
    UNUSED(model);
    canvas_clear(canvas);
    canvas_set_font(canvas, FontPrimary);
    canvas_draw_str_aligned(canvas, 64, 1, AlignCenter, AlignTop, "Pins on the big screen");
    canvas_set_font(canvas, FontSecondary);
    static const char* const lines[][2] = {
        {"Left, Right", "time"},
        {"Up, Down", "choose a pin"},
        {"OK", "trigger on it"},
        {"OK, held", "stop the picture"},
    };
    for(size_t i = 0; i < COUNT_OF(lines); i++) {
        canvas_draw_str(canvas, 2, 22 + i * 9, lines[i][0]);
        canvas_draw_str(canvas, 58, 22 + i * 9, lines[i][1]);
    }
    canvas_draw_str(canvas, 2, 62, "On HDMI and in the USB viewer");
}

static bool remote_view_input(InputEvent* event, void* context) {
    RemoteView* remote = context;
    if(event->key == InputKeyBack || !remote->callback) return false;
    const bool held = event->type == InputTypeLong && event->key == InputKeyOk;
    if(event->type == InputTypeShort || event->type == InputTypeRepeat || held) {
        if(event->type == InputTypeRepeat && event->key == InputKeyOk) return true;
        remote->callback(remote->context, event->key, held);
    }
    return true;
}

RemoteView* remote_view_alloc(void) {
    RemoteView* remote = malloc(sizeof(RemoteView));
    remote->view = view_alloc();
    view_set_context(remote->view, remote);
    view_set_draw_callback(remote->view, remote_view_draw);
    view_set_input_callback(remote->view, remote_view_input);
    return remote;
}

void remote_view_free(RemoteView* remote) {
    view_free(remote->view);
    free(remote);
}

View* remote_view_get_view(RemoteView* remote) {
    return remote->view;
}

void remote_view_set_callback(RemoteView* remote, RemoteViewCallback callback, void* context) {
    remote->callback = callback;
    remote->context = context;
}
