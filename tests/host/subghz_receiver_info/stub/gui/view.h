#pragma once

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define furi_assert(x) assert(x)
#define UNUSED(x)      ((void)(x))

typedef struct {
    char* data;
} FuriString;

static inline FuriString* furi_string_alloc(void) {
    FuriString* s = calloc(1, sizeof(FuriString));
    s->data = calloc(1, 1);
    return s;
}

static inline void furi_string_free(FuriString* s) {
    if(!s) return;
    free(s->data);
    free(s);
}

static inline void furi_string_set(FuriString* s, const char* cstr) {
    free(s->data);
    size_t len = strlen(cstr);
    s->data = malloc(len + 1);
    memcpy(s->data, cstr, len + 1);
}

static inline void furi_string_reset(FuriString* s) {
    furi_string_set(s, "");
}

static inline const char* furi_string_get_cstr(const FuriString* s) {
    return s->data;
}

static inline size_t furi_string_size(const FuriString* s) {
    return strlen(s->data);
}

typedef struct Canvas Canvas;
typedef struct View View;
typedef struct InputEvent InputEvent;

typedef enum {
    ViewModelTypeLocking,
} ViewModelType;

typedef enum {
    ColorBlack,
    ColorWhite,
} Color;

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

typedef void (*ViewDrawCallback)(Canvas* canvas, void* model);
typedef bool (*ViewInputCallback)(InputEvent* event, void* context);

View* view_alloc(void);
void view_free(View* view);
void view_set_context(View* view, void* context);
void view_set_draw_callback(View* view, ViewDrawCallback callback);
void view_set_input_callback(View* view, ViewInputCallback callback);
void view_allocate_model(View* view, ViewModelType type, size_t size);
void* view_get_model(View* view);
void view_commit_model(View* view, bool update);

void canvas_clear(Canvas* canvas);
void canvas_set_color(Canvas* canvas, Color color);
void canvas_set_font(Canvas* canvas, Font font);
void canvas_draw_str_aligned(
    Canvas* canvas,
    int32_t x,
    int32_t y,
    Align horizontal,
    Align vertical,
    const char* str);
void canvas_draw_icon(Canvas* canvas, int32_t x, int32_t y, const void* icon);

#define with_view_model(view, model_decl, body, update) \
    do {                                                \
        model_decl = view_get_model(view);              \
        body                                            \
        view_commit_model(view, update);                \
    } while(0)
