#pragma once

#include <furi.h>

typedef struct View View;
typedef struct Canvas Canvas;
typedef struct Icon Icon;

typedef enum {
    ViewModelTypeNone,
    ViewModelTypeLockFree,
    ViewModelTypeLocking,
} ViewModelType;

typedef enum {
    InputKeyUp,
    InputKeyDown,
    InputKeyRight,
    InputKeyLeft,
    InputKeyOk,
    InputKeyBack,
} InputKey;

typedef enum {
    InputTypePress,
    InputTypeRelease,
    InputTypeShort,
    InputTypeLong,
    InputTypeRepeat,
} InputType;

typedef struct {
    InputKey key;
    InputType type;
} InputEvent;

typedef enum {
    FontPrimary,
    FontSecondary,
} Font;

typedef enum {
    AlignLeft,
    AlignRight,
    AlignTop,
    AlignBottom,
    AlignCenter,
} Align;

typedef enum {
    ColorWhite,
    ColorBlack,
} Color;

typedef void (*ViewDrawCallback)(Canvas* canvas, void* model);
typedef bool (*ViewInputCallback)(InputEvent* event, void* context);
typedef void (*ViewNavigationCallback)(void* context);
typedef void (*ViewCallback)(void* context);

View* view_alloc(void);
void view_free(View* view);
void view_set_context(View* view, void* context);
void view_allocate_model(View* view, ViewModelType type, size_t size);
void view_set_draw_callback(View* view, ViewDrawCallback callback);
void view_set_input_callback(View* view, ViewInputCallback callback);
void view_set_exit_callback(View* view, ViewCallback callback);
void view_set_previous_callback(View* view, ViewNavigationCallback callback);
void* view_get_model(View* view);
void view_commit_model(View* view, bool update);

void canvas_set_font(Canvas* canvas, Font font);
void canvas_set_bitmap_mode(Canvas* canvas, bool alpha);
void canvas_set_color(Canvas* canvas, Color color);
void canvas_draw_icon(Canvas* canvas, int32_t x, int32_t y, const Icon* icon);

#define with_view_model_cpp(view, model_type, model_var, code, update) \
    do {                                                               \
        model_type* model_var = view_get_model(view);                  \
        {                                                              \
            code                                                       \
        }                                                              \
        view_commit_model(view, update);                               \
    } while(0)

#define with_view_model(view, model_decl, code, update) \
    do {                                                \
        model_decl = view_get_model(view);              \
        {                                               \
            code                                        \
        }                                               \
        view_commit_model(view, update);                \
    } while(0)
