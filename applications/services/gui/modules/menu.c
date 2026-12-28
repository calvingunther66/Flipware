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
#include <gui/view_i.h>
#include <loader/firmware_api/firmware_api.h>
#include <m-array.h>
#include <m-string.h>
#include <momentum/momentum.h>
#include <storage/storage.h>

#define TAG                          "Menu"
#define MENU_STYLE_WORKER_STACK_SIZE 2048U

typedef enum {
    MenuStyleWorkerFlagRequest = (1U << 0),
    MenuStyleWorkerFlagStop = (1U << 1),
} MenuStyleWorkerFlag;

#define MENU_STYLE_WORKER_FLAGS_ALL (MenuStyleWorkerFlagRequest | MenuStyleWorkerFlagStop)

struct Menu {
    View* view;

    ViewScrollTimer scroll;
    FuriThread* style_worker;
    PluginManager* style_plugin_manager;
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
    bool scroll_needed;

    const MenuStylePlugin* style_plugin;
    MenuStyle loaded_style;
    MenuStyle requested_style;
    uint32_t style_request_seq;
    uint32_t style_handled_seq;
    bool style_load_failed;
    bool style_worker_stop;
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
    [MenuStyleGrid] = "menu_style_grid",
    [MenuStyleMacintosh] = "menu_style_macintosh",
    [MenuStyle3D] = "menu_style_3d",
    [MenuStyleTerminal] = "menu_style_terminal",
    [MenuStyleEurocorp] = "menu_style_eurocorp",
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

static void menu_helper_input_horizontal(MenuModel* model, InputKey key) {
    size_t count = MenuItemArray_size(model->items);
    if(count == 0) return;

    size_t position = model->position;
    size_t vertical_offset = model->vertical_offset;

    switch(key) {
    case InputKeyLeft:
        if(position > 0) {
            position--;
            if(vertical_offset && vertical_offset == position) {
                vertical_offset--;
            }
        } else {
            position = count - 1;
            vertical_offset = count - 8;
        }
        model->vertical_offset = vertical_offset;
        break;
    case InputKeyRight:
        if(position < count - 1) {
            position++;
            if(vertical_offset < count - 8 && vertical_offset == position - 7) {
                vertical_offset++;
            }
        } else {
            position = 0;
            vertical_offset = 0;
        }
        model->vertical_offset = vertical_offset;
        break;
    default:
        break;
    }

    menu_model_set_position(model, position);
}

static void menu_helper_input_two_column(MenuModel* model, InputKey key, size_t column_height) {
    size_t count = MenuItemArray_size(model->items);
    if(count == 0 || column_height == 0) return;

    size_t position = model->position;
    switch(key) {
    case InputKeyUp:
        if(position > 0) {
            position--;
        } else {
            position = count - 1;
        }
        break;
    case InputKeyDown:
        if(position < count - 1) {
            position++;
        } else {
            position = 0;
        }
        break;
    case InputKeyLeft:
    case InputKeyRight:
        if((position % (column_height * 2)) < column_height) {
            position = position + column_height;
        } else {
            position = position - column_height;
        }
        break;
    default:
        break;
    }

    menu_model_set_position(model, position);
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
    .input_horizontal = menu_helper_input_horizontal,
    .input_two_column = menu_helper_input_two_column,
};

static MenuStyle menu_normalize_style(MenuStyle style) {
    if(style >= MenuStyleCount || style == MenuStyleList ||
       menu_style_plugin_names[style] == NULL) {
        return MenuStyleList;
    }
    return style;
}

static void menu_request_style_plugin(Menu* menu, bool force_retry, bool update_on_clear) {
    MenuStyle desired = menu_normalize_style(momentum_settings.menu_style);
    bool notify_worker = false;
    bool need_update = false;

    with_view_model(
        menu->view,
        MenuModel * model,
        {
            if(force_retry) {
                model->style_load_failed = false;
            }

            bool request_active = (model->style_request_seq != model->style_handled_seq);

            if(desired == MenuStyleList) {
                bool had_active_plugin = (model->style_plugin != NULL);
                bool had_style_state = had_active_plugin || model->loaded_style != MenuStyleList;
                if(had_style_state) {
                    model->style_plugin = NULL;
                    model->loaded_style = MenuStyleList;
                    need_update = (had_active_plugin && update_on_clear);
                    if(need_update) {
                        model->scroll_counter = 0;
                    }
                }
                model->style_load_failed = false;
                if(had_style_state || model->requested_style != MenuStyleList || request_active) {
                    model->requested_style = MenuStyleList;
                    model->style_request_seq++;
                    notify_worker = true;
                }
            } else {
                bool already_loaded =
                    (model->loaded_style == desired && model->style_plugin != NULL);
                bool already_failed = (model->loaded_style == desired && model->style_load_failed);
                bool already_pending = (request_active && model->requested_style == desired);

                if(!already_loaded && !already_failed && !already_pending) {
                    model->requested_style = desired;
                    model->style_request_seq++;
                    notify_worker = true;
                }
            }
        },
        need_update);

    if(need_update) {
        view_scroll_timer_arm(&menu->scroll);
    }

    if(notify_worker) {
        furi_thread_flags_set(furi_thread_get_id(menu->style_worker), MenuStyleWorkerFlagRequest);
    }
}

static int32_t menu_style_worker(void* context) {
    Menu* menu = context;

    while(true) {
        MenuStyle desired = MenuStyleList;
        uint32_t seq = 0;
        bool has_work = false;
        bool should_stop = false;

        with_view_model(
            menu->view,
            MenuModel * model,
            {
                should_stop = model->style_worker_stop;
                if(!should_stop && model->style_request_seq != model->style_handled_seq) {
                    desired = model->requested_style;
                    seq = model->style_request_seq;
                    has_work = true;
                }
            },
            false);

        if(should_stop) {
            break;
        }

        if(!has_work) {
            uint32_t flags = furi_thread_flags_wait(
                MENU_STYLE_WORKER_FLAGS_ALL, FuriFlagWaitAny, FuriWaitForever);
            if(flags & FuriFlagError) {
                continue;
            }
            if(flags & MenuStyleWorkerFlagStop) {
                break;
            }
            continue;
        }

        if(desired == MenuStyleList) {
            PluginManager* old_pm = menu->style_plugin_manager;
            menu->style_plugin_manager = NULL;
            if(old_pm) {
                plugin_manager_free(old_pm);
            }

            with_view_model(
                menu->view,
                MenuModel * model,
                {
                    if(!model->style_worker_stop && model->style_request_seq == seq) {
                        model->style_plugin = NULL;
                        model->loaded_style = MenuStyleList;
                        model->style_load_failed = false;
                        model->style_handled_seq = seq;
                    }
                },
                false);
            continue;
        }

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

        bool loaded_ok = (plugin && plugin->draw && plugin->input);
        if(!loaded_ok) {
            FURI_LOG_W(TAG, "Failed to load menu style %s, falling back to List", path_cstr);
            plugin_manager_free(pm);
            pm = NULL;
            plugin = NULL;
        }

        furi_string_free(path);

        bool commit = false;
        bool trigger_update = false;
        with_view_model(
            menu->view,
            MenuModel * model,
            {
                if(!model->style_worker_stop && model->style_request_seq == seq) {
                    commit = true;
                    if(loaded_ok) {
                        model->style_plugin = plugin;
                        model->loaded_style = desired;
                        model->style_load_failed = false;
                        trigger_update = true;
                    } else {
                        trigger_update = (model->style_plugin != NULL);
                        model->style_plugin = NULL;
                        model->loaded_style = desired;
                        model->style_load_failed = true;
                    }
                    if(trigger_update) {
                        model->scroll_counter = 0;
                    }
                    model->style_handled_seq = seq;
                }
            },
            trigger_update);

        if(trigger_update) {
            view_scroll_timer_arm(&menu->scroll);
        }

        if(commit) {
            PluginManager* old_pm = menu->style_plugin_manager;
            menu->style_plugin_manager = pm;
            if(old_pm) {
                plugin_manager_free(old_pm);
            }
        } else if(pm) {
            plugin_manager_free(pm);
        }
    }

    return 0;
}

static void menu_draw_callback(Canvas* canvas, void* _model) {
    MenuModel* model = _model;
    bool scroll_needed = false;

    canvas_clear(canvas);

    size_t items_count = MenuItemArray_size(model->items);
    if(items_count) {
        if(momentum_settings.menu_style != MenuStyleList &&
           momentum_settings.menu_style == model->loaded_style && model->style_plugin &&
           model->style_plugin->draw) {
            canvas_reset_scroll_overflow(canvas);
            model->style_plugin->draw(canvas, model, &menu_style_helpers);
            scroll_needed = canvas_has_scroll_overflow(canvas);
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
                canvas_reset_scroll_overflow(canvas);
                elements_scrollable_text_line(
                    canvas, 22, 14 + 22 * i, 98, name, scroll_counter, false);
                if(i == 1) {
                    scroll_needed = canvas_has_scroll_overflow(canvas);
                }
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

    model->scroll_needed = scroll_needed;
}

static bool menu_input_callback(InputEvent* event, void* context) {
    Menu* menu = context;
    bool consumed = true;

    menu_request_style_plugin(menu, false, true);

    if(event->type == InputTypeShort || event->type == InputTypeRepeat) {
        if(event->key == InputKeyOk) {
            if(event->type != InputTypeRepeat) {
                menu_process_ok(menu);
            }
        } else if(
            event->key == InputKeyUp || event->key == InputKeyDown || event->key == InputKeyLeft ||
            event->key == InputKeyRight) {
            bool handled_by_plugin = false;
            with_view_model(
                menu->view,
                MenuModel * model,
                {
                    if(momentum_settings.menu_style != MenuStyleList &&
                       model->loaded_style == momentum_settings.menu_style &&
                       model->style_plugin && model->style_plugin->input) {
                        model->style_plugin->input(event, model, &menu_style_helpers);
                        handled_by_plugin = true;
                    }
                },
                handled_by_plugin);
            if(!handled_by_plugin) {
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
            view_scroll_timer_arm(&menu->scroll);
        } else {
            consumed = false;
        }
    } else {
        consumed = false;
    }

    return consumed;
}

static void menu_enter(void* context) {
    Menu* menu = context;
    menu->scroll.active = true;
    menu_request_style_plugin(menu, true, false);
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
    view_scroll_timer_arm(&menu->scroll);
}

static void menu_exit(void* context) {
    Menu* menu = context;
    view_scroll_timer_exit(&menu->scroll);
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
}

Menu* menu_alloc(void) {
    Menu* menu = malloc(sizeof(Menu));
    menu->view = view_alloc();
    menu->style_plugin_manager = NULL;

    view_set_context(menu->view, menu);
    view_allocate_model(menu->view, ViewModelTypeLocking, sizeof(MenuModel));
    view_set_draw_callback(menu->view, menu_draw_callback);
    view_set_input_callback(menu->view, menu_input_callback);
    view_set_enter_callback(menu->view, menu_enter);
    view_set_exit_callback(menu->view, menu_exit);

    view_scroll_timer_init(
        &menu->scroll,
        menu->view,
        offsetof(MenuModel, scroll_counter),
        offsetof(MenuModel, scroll_needed));

    with_view_model(
        menu->view,
        MenuModel * model,
        {
            MenuItemArray_init(model->items);
            model->position = 0;
            model->scroll_counter = 0;
            model->vertical_offset = 0;
            model->scroll_needed = false;
            model->style_plugin = NULL;
            model->loaded_style = MenuStyleList;
            model->requested_style = MenuStyleList;
            model->style_request_seq = 0;
            model->style_handled_seq = 0;
            model->style_load_failed = false;
            model->style_worker_stop = false;
        },
        true);

    menu->style_worker = furi_thread_alloc_ex(
        "MenuStyleWorker", MENU_STYLE_WORKER_STACK_SIZE, menu_style_worker, menu);
    furi_thread_start(menu->style_worker);

    return menu;
}

void menu_free(Menu* menu) {
    furi_check(menu);

    with_view_model(
        menu->view,
        MenuModel * model,
        {
            model->style_worker_stop = true;
            model->style_plugin = NULL;
            model->loaded_style = MenuStyleList;
        },
        false);
    furi_thread_flags_set(furi_thread_get_id(menu->style_worker), MenuStyleWorkerFlagStop);
    furi_thread_join(menu->style_worker);
    furi_thread_free(menu->style_worker);

    menu_reset(menu);
    if(menu->style_plugin_manager) {
        plugin_manager_free(menu->style_plugin_manager);
        menu->style_plugin_manager = NULL;
    }
    with_view_model(menu->view, MenuModel * model, { MenuItemArray_clear(model->items); }, false);
    view_free(menu->view);
    view_scroll_timer_deinit(&menu->scroll);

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
            model->scroll_counter = 0;
        },
        true);

    view_scroll_timer_arm(&menu->scroll);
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
