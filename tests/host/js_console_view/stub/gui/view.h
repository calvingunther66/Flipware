#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct View View;
typedef struct Canvas Canvas;
typedef struct InputEvent InputEvent;

typedef enum {
    ColorWhite = 0,
    ColorBlack = 1,
} Color;

typedef enum {
    FontPrimary,
    FontSecondary,
} Font;

typedef enum {
    ViewModelTypeNone,
    ViewModelTypeLockFree,
    ViewModelTypeLocking,
} ViewModelType;

typedef void (*ViewDrawCallback)(Canvas* canvas, void* model);
typedef bool (*ViewInputCallback)(InputEvent* event, void* context);
typedef void (*ViewUpdateCallback)(View* view, void* context);

View* view_alloc(void);
void view_free(View* view);
void view_set_draw_callback(View* view, ViewDrawCallback callback);
void view_set_input_callback(View* view, ViewInputCallback callback);
void view_set_update_callback(View* view, ViewUpdateCallback callback);
void view_set_update_callback_context(View* view, void* context);
void view_allocate_model(View* view, ViewModelType type, size_t size);
void* view_get_model(View* view);
void view_commit_model(View* view, bool update);

void canvas_set_color(Canvas* canvas, Color color);
void canvas_set_font(Canvas* canvas, Font font);
void canvas_set_custom_u8g2_font(Canvas* canvas, const uint8_t* font);
uint8_t canvas_current_font_height(const Canvas* canvas);
void canvas_draw_str(Canvas* canvas, int32_t x, int32_t y, const char* str);

#define with_view_model(view, type, code, update) \
    {                                             \
        type = view_get_model(view);              \
        {code};                                   \
        view_commit_model(view, update);          \
    }
