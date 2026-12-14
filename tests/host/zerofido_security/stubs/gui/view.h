#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <gui/gui.h>
#include <input/input.h>

#define VIEW_NONE   0xFFFFFFFFU
#define VIEW_IGNORE 0xFFFFFFFEU

typedef struct View View;
typedef void (*ViewDrawCallback)(Canvas* canvas, void* model);
typedef bool (*ViewInputCallback)(InputEvent* event, void* context);
typedef uint32_t (*ViewNavigationCallback)(void* context);

typedef enum {
    ViewModelTypeNone,
    ViewModelTypeLockFree,
    ViewModelTypeLocking,
} ViewModelType;

struct View {
    ViewDrawCallback draw_callback;
    ViewInputCallback input_callback;
    ViewNavigationCallback previous_callback;
    void* context;
    void* model;
    size_t model_size;
};

View* view_alloc(void);
void view_free(View* view);
void view_allocate_model(View* view, ViewModelType type, size_t size);
void view_set_context(View* view, void* context);
void view_set_draw_callback(View* view, ViewDrawCallback callback);
void view_set_input_callback(View* view, ViewInputCallback callback);
void view_set_previous_callback(View* view, ViewNavigationCallback callback);
void* view_get_model(View* view);
void view_commit_model(View* view, bool update);

#define with_view_model(view, type, code, update) \
    {                                             \
        type = view_get_model(view);              \
        {code};                                   \
        view_commit_model(view, update);          \
    }
