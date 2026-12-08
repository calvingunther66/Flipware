#include "menu.h"
#include "menu_style_plugin.h"

#include <assets_icons.h>
#include <dolphin/dolphin_i.h>
#include <dolphin/helpers/dolphin_state.h>
#include <flipper_application/plugins/plugin_manager.h>
#include <furi.h>
#include <furi_hal.h>
#include <gui/canvas_i.h>
#include <gui/elements.h>
#include <gui/icon_animation_i.h>
#include <gui/icon_i.h>
#include <loader/firmware_api/firmware_api.h>
#include <m-array.h>
#include <m-string.h>
#include <momentum/momentum.h>
#include <storage/storage.h>

#define TAG "Menu"

struct Menu {
    View* view;

    FuriTimer* scroll_timer;
    PluginManager* style_plugin_manager;
    const MenuStylePlugin* style_plugin;
    MenuStyle loaded_style;
    bool style_load_failed;
};

struct MenuItem {
    const char* label;
    IconAnimation* icon;
    uint32_t index;
    MenuItemCallback callback;
    void* callback_context;
};

ARRAY_DEF(MenuItemArray, MenuItem, M_POD_OPLIST); //-V658

#define M_OPL_MenuItemArray_t() ARRAY_OPLIST(MenuItemArray, M_POD_OPLIST)

struct MenuModel {
    MenuItemArray_t items;
    size_t position;

    size_t scroll_counter;
    size_t vertical_offset;

    const MenuStylePlugin* style_plugin;
    MenuStyle loaded_style;
};

static const char* const menu_style_plugin_names[MenuStyleCount] = {
    [MenuStyleList] = NULL,
    [MenuStyleWii] = "menu_style_wii",
    [MenuStyleDsi] = "menu_style_dsi",
    [MenuStylePs4] = "menu_style_ps4",
    [MenuStyleVertical] = "menu_style_vertical",
    [MenuStyleC64] = "menu_style_c64",
    [MenuStyleCompact] = "menu_style_compact",
    [MenuStyleMNTM] = "menu_style_mntm",
    [MenuStyleCoverFlow] = "menu_style_coverflow",
};

static void menu_process_up(Menu* menu);
static void menu_process_down(Menu* menu);
static void menu_process_ok(Menu* menu);

static void menu_get_name(const MenuItem* item, FuriString* name, bool shorter) {
    furi_string_set(name, item->label);
    if(shorter) {
        if(!furi_string_cmp(name, "Flipware")) {
            furi_string_set(name, "FLPW");
            return;
        } else if(!furi_string_cmp(name, "125 kHz RFID")) {
            furi_string_set(name, "RFID");
            return;
        } else if(!furi_string_cmp(name, "Sub-GHz")) {
            furi_string_set(name, "SubGHz");
            return;
        }
    }
    if(furi_string_start_with_str(name, "[")) {
        size_t trim = furi_string_search_str(name, "] ", 1);
        if(trim != FURI_STRING_FAILURE) {
            furi_string_right(name, trim + 2);
        }
    }
}

static void menu_centered_icon(
    Canvas* canvas,
    const MenuItem* item,
    size_t x,
    size_t y,
    size_t width,
    size_t height) {
    canvas_draw_icon_animation(
        canvas,
        x + (width - item->icon->icon->width) / 2,
        y + (height - item->icon->icon->height) / 2,
        item->icon);
}

static void menu_centered_icon_scaled(
    Canvas* canvas,
    const MenuItem* item,
    size_t x,
    size_t y,
    size_t width,
    size_t height,
    size_t width_scale,
    size_t height_scale) {
    canvas_draw_icon_animation_ex(
        canvas,
        x + (width - item->icon->icon->width) / 2,
        y + (height - item->icon->icon->height) / 2,
        width_scale,
        height_scale,
        item->icon);
}

static size_t menu_scroll_counter(const MenuModel* model, bool selected) {
    if(!selected) return 0;
    size_t scroll_counter = model->scroll_counter;
    if(scroll_counter > 0) {
        scroll_counter--;
    }
    return scroll_counter;
}

static void menu_model_set_position(MenuModel* model, size_t position) {
    if(position < MenuItemArray_size(model->items) && position != model->position) {
        model->scroll_counter = 0;

        MenuItem* item = MenuItemArray_get(model->items, model->position);
        icon_animation_stop(item->icon);

        item = MenuItemArray_get(model->items, position);
        icon_animation_start(item->icon);

        model->position = position;
    }
}

static size_t menu_helper_items_count(const MenuModel* model) {
    return MenuItemArray_size(model->items);
}

static const MenuItem* menu_helper_get_item(const MenuModel* model, size_t index) {
    return MenuItemArray_cget(model->items, index);
}

static size_t menu_helper_get_position(const MenuModel* model) {
    return model->position;
}

static size_t menu_helper_get_vertical_offset(const MenuModel* model) {
    return model->vertical_offset;
}

static void menu_helper_set_vertical_offset(MenuModel* model, size_t offset) {
    model->vertical_offset = offset;
}

static uint8_t menu_helper_dolphin_level(void) {
    Dolphin* dolphin = furi_record_open(RECORD_DOLPHIN);
    uint8_t level = dolphin_get_level(dolphin->state->data.icounter);
    furi_record_close(RECORD_DOLPHIN);
    return level;
}

static const MenuStyleHelpers menu_style_helpers = {
    .items_count = menu_helper_items_count,
    .get_item = menu_helper_get_item,
    .get_position = menu_helper_get_position,
    .set_position = menu_model_set_position,
    .get_vertical_offset = menu_helper_get_vertical_offset,
    .set_vertical_offset = menu_helper_set_vertical_offset,
    .scroll_counter = menu_scroll_counter,
    .get_name = menu_get_name,
    .centered_icon = menu_centered_icon,
    .centered_icon_scaled = menu_centered_icon_scaled,
    .set_orientation = canvas_set_orientation,
    .dolphin_level = menu_helper_dolphin_level,
};

static void menu_unload_style_plugin(Menu* menu, bool update) {
    with_view_model(
        menu->view,
        MenuModel * model,
        {
            model->style_plugin = NULL;
            model->loaded_style = MenuStyleList;
        },
        update);

    if(menu->style_plugin_manager) {
        plugin_manager_free(menu->style_plugin_manager);
        menu->style_plugin_manager = NULL;
    }

    menu->style_plugin = NULL;
    menu->loaded_style = MenuStyleList;
}

static void menu_ensure_style_plugin(Menu* menu, bool update) {
    MenuStyle desired = momentum_settings.menu_style;
    if(desired >= MenuStyleCount || desired == MenuStyleList ||
       menu_style_plugin_names[desired] == NULL) {
        if(menu->style_plugin_manager || menu->style_plugin ||
           menu->loaded_style != MenuStyleList) {
            menu_unload_style_plugin(menu, update);
        }
        menu->style_load_failed = false;
        return;
    }

    if(menu->loaded_style == desired && (menu->style_plugin != NULL || menu->style_load_failed)) {
        return;
    }

    menu_unload_style_plugin(menu, false);

    PluginManager* pm = plugin_manager_alloc(
        MENU_STYLE_PLUGIN_APP_ID, MENU_STYLE_PLUGIN_API_VERSION, firmware_api_interface);
    FuriString* path = furi_string_alloc_printf(
        EXT_PATH("apps_data/gui/plugins/%s.fal"), menu_style_plugin_names[desired]);
    const char* path_cstr = furi_string_get_cstr(path);

    PluginManagerError error = plugin_manager_load_single(pm, path_cstr);
    const MenuStylePlugin* plugin = NULL;
    if(error == PluginManagerErrorNone && plugin_manager_get_count(pm) > 0) {
        plugin = plugin_manager_get_ep(pm, 0);
    }

    if(plugin && plugin->draw && plugin->input) {
        menu->style_plugin_manager = pm;
        menu->style_plugin = plugin;
        menu->loaded_style = desired;
        menu->style_load_failed = false;

        with_view_model(
            menu->view,
            MenuModel * model,
            {
                model->style_plugin = plugin;
                model->loaded_style = desired;
            },
            update);
    } else {
        FURI_LOG_W(TAG, "Failed to load menu style %s, falling back to List", path_cstr);
        plugin_manager_free(pm);
        menu->loaded_style = desired;
        menu->style_load_failed = true;
    }

    furi_string_free(path);
}

static void menu_draw_callback(Canvas* canvas, void* _model) {
    MenuModel* model = _model;

    canvas_clear(canvas);

    size_t items_count = MenuItemArray_size(model->items);
    if(items_count) {
        if(momentum_settings.menu_style != MenuStyleList &&
           momentum_settings.menu_style == model->loaded_style && model->style_plugin &&
           model->style_plugin->draw) {
            model->style_plugin->draw(canvas, model, &menu_style_helpers);
        } else {
            size_t position = model->position;
            FuriString* name = furi_string_alloc();
            for(uint8_t i = 0; i < 3; i++) {
                canvas_set_font(canvas, i == 1 ? FontPrimary : FontSecondary);
                size_t shift_position = (position + items_count + i - 1) % items_count;
                MenuItem* item = MenuItemArray_get(model->items, shift_position);
                menu_centered_icon(canvas, item, 4, 3 + 22 * i, 14, 14);
                menu_get_name(item, name, false);
                size_t scroll_counter = menu_scroll_counter(model, i == 1);
                elements_scrollable_text_line(
                    canvas, 22, 14 + 22 * i, 98, name, scroll_counter, false);
            }
            // Frame and scrollbar
            elements_frame(canvas, 0, 21, 128 - 5, 21);
            elements_scrollbar(canvas, position, items_count);
            furi_string_free(name);
        }
    } else {
        canvas_draw_str(canvas, 2, 32, "Empty");
        elements_scrollbar(canvas, 0, 0);
    }
}

static bool menu_input_callback(InputEvent* event, void* context) {
    Menu* menu = context;
    bool consumed = true;

    if(menu->loaded_style != momentum_settings.menu_style) {
        menu_ensure_style_plugin(menu, true);
    }

    if(event->type == InputTypeShort || event->type == InputTypeRepeat) {
        if(event->key == InputKeyOk) {
            if(event->type != InputTypeRepeat) {
                menu_process_ok(menu);
            }
        } else if(
            event->key == InputKeyUp || event->key == InputKeyDown || event->key == InputKeyLeft ||
            event->key == InputKeyRight) {
            if(momentum_settings.menu_style != MenuStyleList &&
               menu->loaded_style == momentum_settings.menu_style && menu->style_plugin &&
               menu->style_plugin->input) {
                with_view_model(
                    menu->view,
                    MenuModel * model,
                    { menu->style_plugin->input(event, model, &menu_style_helpers); },
                    true);
            } else {
                switch(event->key) {
                case InputKeyUp:
                    menu_process_up(menu);
                    break;
                case InputKeyDown:
                    menu_process_down(menu);
                    break;
                default:
                    break;
                }
            }
        } else {
            consumed = false;
        }
    } else {
        consumed = false;
    }

    return consumed;
}

static void menu_scroll_timer_callback(void* context) {
    Menu* menu = context;
    with_view_model(menu->view, MenuModel * model, { model->scroll_counter++; }, true);
}

static void menu_enter(void* context) {
    Menu* menu = context;
    menu->style_load_failed = false;
    menu_ensure_style_plugin(menu, false);
    with_view_model(
        menu->view,
        MenuModel * model,
        {
            if(MenuItemArray_size(model->items)) {
                MenuItem* item = MenuItemArray_get(model->items, model->position);
                icon_animation_start(item->icon);
            }
            model->scroll_counter = 0;
        },
        true);
    furi_timer_start(menu->scroll_timer, 333);
}

static void menu_exit(void* context) {
    Menu* menu = context;
    with_view_model(
        menu->view,
        MenuModel * model,
        {
            if(MenuItemArray_size(model->items)) {
                MenuItem* item = MenuItemArray_get(model->items, model->position);
                icon_animation_stop(item->icon);
            }
        },
        false);
    furi_timer_stop(menu->scroll_timer);
}

Menu* menu_alloc(void) {
    Menu* menu = malloc(sizeof(Menu));
    menu->view = view_alloc();
    menu->style_plugin_manager = NULL;
    menu->style_plugin = NULL;
    menu->loaded_style = MenuStyleList;
    menu->style_load_failed = false;

    view_set_context(menu->view, menu);
    view_allocate_model(menu->view, ViewModelTypeLocking, sizeof(MenuModel));
    view_set_draw_callback(menu->view, menu_draw_callback);
    view_set_input_callback(menu->view, menu_input_callback);
    view_set_enter_callback(menu->view, menu_enter);
    view_set_exit_callback(menu->view, menu_exit);

    menu->scroll_timer = furi_timer_alloc(menu_scroll_timer_callback, FuriTimerTypePeriodic, menu);

    with_view_model(
        menu->view,
        MenuModel * model,
        {
            MenuItemArray_init(model->items);
            model->position = 0;
            model->scroll_counter = 0;
            model->vertical_offset = 0;
            model->style_plugin = NULL;
            model->loaded_style = MenuStyleList;
        },
        true);

    return menu;
}

void menu_free(Menu* menu) {
    furi_check(menu);

    menu_reset(menu);
    menu_unload_style_plugin(menu, false);
    with_view_model(menu->view, MenuModel * model, { MenuItemArray_clear(model->items); }, false);
    view_free(menu->view);
    furi_timer_free(menu->scroll_timer);

    free(menu);
}

View* menu_get_view(Menu* menu) {
    furi_check(menu);
    return menu->view;
}

void menu_add_item(
    Menu* menu,
    const char* label,
    const Icon* icon,
    uint32_t index,
    MenuItemCallback callback,
    void* context) {
    furi_check(menu);
    furi_check(label);

    MenuItem* item = NULL;
    with_view_model(
        menu->view,
        MenuModel * model,
        {
            item = MenuItemArray_push_new(model->items);
            item->label = label;
            item->icon = icon ? icon_animation_alloc(icon) : icon_animation_alloc(&A_Plugins_14);
            view_tie_icon_animation(menu->view, item->icon);
            item->index = index;
            item->callback = callback;
            item->callback_context = context;
        },
        true);
}

void menu_reset(Menu* menu) {
    furi_check(menu);
    with_view_model(
        menu->view,
        MenuModel * model,
        {
            for
                M_EACH(item, model->items, MenuItemArray_t) {
                    icon_animation_stop(item->icon);
                    icon_animation_free(item->icon);
                }

            MenuItemArray_reset(model->items);
            model->position = 0;
        },
        true);
}

static void menu_set_position(Menu* menu, uint32_t position) {
    furi_check(menu);

    with_view_model(
        menu->view, MenuModel * model, { menu_model_set_position(model, position); }, true);
}

uint32_t menu_get_selected_item(Menu* menu) {
    furi_check(menu);

    uint32_t selected_item_index = 0;

    with_view_model(
        menu->view,
        MenuModel * model,
        {
            if(model->position < MenuItemArray_size(model->items)) {
                const MenuItem* item = MenuItemArray_cget(model->items, model->position);
                selected_item_index = item->index;
            }
        },
        false);

    return selected_item_index;
}

void menu_set_selected_item(Menu* menu, uint32_t index) {
    furi_check(menu);

    with_view_model(
        menu->view,
        MenuModel * model,
        {
            size_t position = 0;
            MenuItemArray_it_t it;
            for(MenuItemArray_it(it, model->items); !MenuItemArray_end_p(it);
                MenuItemArray_next(it)) {
                if(index == MenuItemArray_cref(it)->index) {
                    break;
                }
                position++;
            }

            const size_t items_size = MenuItemArray_size(model->items);

            if(position >= items_size) {
                position = 0;
            }

            model->position = position;
        },
        true);
}

static void menu_process_up(Menu* menu) {
    size_t position = 0;
    with_view_model(
        menu->view,
        MenuModel * model,
        {
            size_t count = MenuItemArray_size(model->items);
            position = model->position;
            if(count) {
                if(position > 0) {
                    position--;
                } else {
                    position = count - 1;
                }
            }
        },
        false);
    menu_set_position(menu, position);
}

static void menu_process_down(Menu* menu) {
    size_t position = 0;
    with_view_model(
        menu->view,
        MenuModel * model,
        {
            size_t count = MenuItemArray_size(model->items);
            position = model->position;
            if(count) {
                if(position < count - 1) {
                    position++;
                } else {
                    position = 0;
                }
            }
        },
        false);
    menu_set_position(menu, position);
}

static void menu_process_ok(Menu* menu) {
    MenuItem* item = NULL;
    with_view_model(
        menu->view,
        MenuModel * model,
        {
            if(MenuItemArray_size(model->items)) {
                item = MenuItemArray_get(model->items, model->position);
            }
        },
        true);
    if(item && item->callback) {
        item->callback(item->callback_context, item->index);
    }
}
