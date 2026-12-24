#pragma once

#include <gui/canvas.h>
#include <input/input.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct View View;
typedef void (*ViewDrawCallback)(Canvas* canvas, void* model);
typedef bool (*ViewInputCallback)(InputEvent* event, void* context);

typedef enum {
    ViewModelTypeLocking,
    ViewModelTypeLockFree,
} ViewModelType;

typedef enum {
    ViewOrientationHorizontal,
    ViewOrientationVertical,
} ViewOrientation;

View* view_alloc(void);
void view_free(View* view);
void view_allocate_model(View* view, ViewModelType type, size_t size);
void* view_get_model(View* view);
void view_commit_model(View* view, bool update);
void view_set_draw_callback(View* view, ViewDrawCallback callback);
void view_set_input_callback(View* view, ViewInputCallback callback);
void view_set_context(View* view, void* context);
void view_set_orientation(View* view, ViewOrientation orientation);

#define with_view_model(view, type_and_name, block, update) \
    do {                                                    \
        type_and_name = view_get_model(view);               \
        block;                                              \
        view_commit_model(view, update);                    \
    } while(0)
