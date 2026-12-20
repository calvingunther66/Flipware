#pragma once

#include <gui/canvas.h>
#include <input/input.h>
#include <furi.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MENU_STYLE_PLUGIN_APP_ID      "gui"
#define MENU_STYLE_PLUGIN_API_VERSION 2

typedef struct MenuModel MenuModel;
typedef struct MenuItem MenuItem;

typedef struct {
    size_t (*items_count)(const MenuModel* model);
    const MenuItem* (*get_item)(const MenuModel* model, size_t index);
    size_t (*get_position)(const MenuModel* model);
    void (*set_position)(MenuModel* model, size_t position);
    size_t (*get_vertical_offset)(const MenuModel* model);
    void (*set_vertical_offset)(MenuModel* model, size_t offset);
    size_t (*scroll_counter)(const MenuModel* model, bool selected);
    void (*get_name)(const MenuItem* item, FuriString* name, bool shorter);
    void (*centered_icon)(
        Canvas* canvas,
        const MenuItem* item,
        size_t x,
        size_t y,
        size_t width,
        size_t height);
    void (*centered_icon_scaled)(
        Canvas* canvas,
        const MenuItem* item,
        size_t x,
        size_t y,
        size_t width,
        size_t height,
        size_t width_scale,
        size_t height_scale);
    void (*set_orientation)(Canvas* canvas, CanvasOrientation orientation);
    uint8_t (*dolphin_level)(void);
    void (*input_horizontal)(MenuModel* model, InputKey key);
    void (*input_two_column)(MenuModel* model, InputKey key, size_t column_height);
} MenuStyleHelpers;

typedef struct {
    void (*draw)(Canvas* canvas, MenuModel* model, const MenuStyleHelpers* helpers);
    void (*input)(const InputEvent* event, MenuModel* model, const MenuStyleHelpers* helpers);
} MenuStylePlugin;

#ifdef __cplusplus
}
#endif
