#pragma once

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define UNUSED(x)      ((void)(x))
#define furi_assert(x) assert(x)

typedef struct FuriString FuriString;
FuriString* furi_string_alloc(void);
void furi_string_free(FuriString* str);
void furi_string_reset(FuriString* str);
void furi_string_set(FuriString* str, const char* cstr);
void furi_string_cat(FuriString* str, const char* cstr);
const char* furi_string_get_cstr(const FuriString* str);

typedef struct Canvas Canvas;
typedef struct View View;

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
    ViewModelTypeNone,
    ViewModelTypeLockFree,
    ViewModelTypeLocking,
} ViewModelType;

typedef void (*ViewDrawCallback)(Canvas* canvas, void* model);
typedef bool (*ViewInputCallback)(InputEvent* event, void* context);
typedef void (*ViewUpdateCallback)(View* view, void* context);

View* view_alloc(void);
void view_free(View* view);
void view_set_context(View* view, void* context);
void view_set_draw_callback(View* view, ViewDrawCallback callback);
void view_set_input_callback(View* view, ViewInputCallback callback);
void view_set_update_callback(View* view, ViewUpdateCallback callback);
void view_set_update_callback_context(View* view, void* context);
void view_allocate_model(View* view, ViewModelType type, size_t size);
void* view_get_model(View* view);
void view_commit_model(View* view, bool update);
void view_unlock_model(View* view);

#define with_view_model(view, type_and_name, code, update) \
    do {                                                   \
        type_and_name = view_get_model(view);              \
        { code; }                                          \
        view_commit_model(view, update);                   \
    } while(0)

void canvas_set_font(Canvas* canvas, Font font);
void canvas_draw_str_aligned(
    Canvas* canvas,
    int32_t x,
    int32_t y,
    Align horizontal,
    Align vertical,
    const char* str);
