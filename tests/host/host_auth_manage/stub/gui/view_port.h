#pragma once
#include <stdbool.h>
#include <stddef.h>
typedef struct Canvas Canvas;
typedef struct ViewPort ViewPort;
typedef struct InputEvent InputEvent;
typedef enum {
    FontPrimary,
    FontSecondary,
    FontKeyboard
} Font;
typedef enum {
    AlignCenter,
    AlignTop,
    AlignBottom
} Align;
typedef void (*ViewPortDrawCallback)(Canvas* canvas, void* context);
typedef void (*ViewPortInputCallback)(InputEvent* event, void* context);
ViewPort* view_port_alloc(void);
void view_port_free(ViewPort* vp);
void view_port_draw_callback_set(ViewPort* vp, ViewPortDrawCallback cb, void* ctx);
void view_port_input_callback_set(ViewPort* vp, ViewPortInputCallback cb, void* ctx);
void view_port_update(ViewPort* vp);
void view_port_enabled_set(ViewPort* vp, bool enabled);
size_t canvas_width(const Canvas* canvas);
void canvas_clear(Canvas* canvas);
void canvas_set_font(Canvas* canvas, Font font);
void canvas_draw_str_aligned(Canvas* canvas, int x, int y, Align h, Align v, const char* str);
