#pragma once
/*
 * The Flipper as a remote control of the big screen: says what the buttons do,
 * and passes them on.
 */
#include <gui/view.h>
#include <input/input.h>

typedef struct RemoteView RemoteView;
typedef void (*RemoteViewCallback)(void* context, InputKey key, bool held);

RemoteView* remote_view_alloc(void);
void remote_view_free(RemoteView* remote);
View* remote_view_get_view(RemoteView* remote);
void remote_view_set_callback(RemoteView* remote, RemoteViewCallback callback, void* context);
