#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <gui/canvas_i.h>
#include <gui/view.h>

typedef enum {
    ViewModelTypeLockFree,
    ViewModelTypeLocking,
} ViewModelType;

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

typedef void (*ViewDrawCallback)(Canvas* canvas, void* model);
typedef bool (*ViewInputCallback)(InputEvent* event, void* context);
typedef void (*ViewCallback)(void* context);

typedef struct {
    int dummy;
} ViewScrollTimer;

View* view_alloc(void);
void view_free(View* view);
void view_allocate_model(View* view, ViewModelType type, size_t size);
void view_set_context(View* view, void* context);
void view_set_draw_callback(View* view, ViewDrawCallback callback);
void view_set_input_callback(View* view, ViewInputCallback callback);
void view_set_enter_callback(View* view, ViewCallback callback);
void view_set_exit_callback(View* view, ViewCallback callback);

void view_scroll_timer_init(
    ViewScrollTimer* scroll,
    View* view,
    size_t scroll_counter_offset,
    size_t scroll_needed_offset);
void view_scroll_timer_deinit(ViewScrollTimer* scroll);
void view_scroll_timer_enter(ViewScrollTimer* scroll);
void view_scroll_timer_exit(ViewScrollTimer* scroll);
void view_scroll_timer_arm(ViewScrollTimer* scroll);
