#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include <input/input.h>
#include <gui/canvas.h>
#include <gui/icon_animation.h>

typedef struct View View;

typedef void (*ViewDrawCallback)(Canvas* canvas, void* model);
typedef bool (*ViewInputCallback)(InputEvent* event, void* context);
typedef void (*ViewCallback)(void* context);
typedef void (*ViewUpdateCallback)(View* view, void* context);

typedef enum {
    ViewModelTypeNone,
    ViewModelTypeLockFree,
    ViewModelTypeLocking,
} ViewModelType;

View* view_alloc(void);
void view_free(View* view);
void view_set_context(View* view, void* context);
void view_allocate_model(View* view, ViewModelType type, size_t size);
void view_set_draw_callback(View* view, ViewDrawCallback callback);
void view_set_input_callback(View* view, ViewInputCallback callback);
void view_set_enter_callback(View* view, ViewCallback callback);
void view_set_exit_callback(View* view, ViewCallback callback);
void view_tie_icon_animation(View* view, IconAnimation* icon_animation);
void* view_get_model(View* view);
void view_commit_model(View* view, bool update);

#define with_view_model(view, type, code, update) \
    {                                             \
        type = view_get_model(view);              \
        {code};                                   \
        view_commit_model(view, update);          \
    }
