#include <assert.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "archive/archive_i.h"
#include "archive/helpers/archive_apps.h"
#include "archive/helpers/archive_browser.h"

struct Widget {
    unsigned button_count;
    GuiButtonType button_types[4];
    char button_texts[4][32];
    ButtonCallback button_cbs[4];
    void* button_ctxs[4];

    unsigned text_box_count;
    uint8_t tb_x;
    uint8_t tb_y;
    uint8_t tb_width;
    uint8_t tb_height;
    Align tb_h_align;
    Align tb_v_align;
    bool tb_strip_to_dots;
    char tb_text[512];

    unsigned reset_count;
};

struct ViewDispatcher {
    unsigned switch_count;
    uint32_t last_view;
    unsigned custom_event_count;
    uint32_t last_custom_event;
};

struct SceneManager {
    unsigned previous_scene_calls;
};

static struct {
    ArchiveFile_t* current_file;
    unsigned get_name_calls;
    unsigned delete_file_calls;
    char last_deleted_file[512];
    unsigned app_delete_calls;
    char last_deleted_app[512];
    unsigned loading_show_calls;
    unsigned loading_hide_calls;
    bool loading_active;
} g_mock;

static void reset_mocks(ArchiveApp* app, Widget* widget, ViewDispatcher* vd, SceneManager* sm) {
    memset(&g_mock, 0, sizeof(g_mock));
    memset(widget, 0, sizeof(*widget));
    memset(vd, 0, sizeof(*vd));
    memset(sm, 0, sizeof(*sm));
    memset(app, 0, sizeof(*app));
    app->widget = widget;
    app->view_dispatcher = vd;
    app->scene_manager = sm;
    app->browser = (ArchiveBrowserView*)0x1;
}

/* Mock implementations of Archive and GUI APIs called by archive_scene_delete.c */

ArchiveFile_t* archive_get_current_file(ArchiveBrowserView* browser) {
    assert(browser != NULL);
    return g_mock.current_file;
}

const char* archive_get_name(ArchiveBrowserView* browser) {
    assert(browser != NULL);
    g_mock.get_name_calls++;
    /* Matches archive_browser.c: dereferences selected->path without null check */
    assert(g_mock.current_file != NULL);
    return furi_string_get_cstr(g_mock.current_file->path);
}

void archive_show_loading_popup(ArchiveApp* context, bool show) {
    assert(context != NULL);
    if(show) {
        g_mock.loading_show_calls++;
        g_mock.loading_active = true;
    } else {
        g_mock.loading_hide_calls++;
        g_mock.loading_active = false;
    }
}

void archive_app_delete_file(void* context, const char* path) {
    assert(context != NULL);
    assert(path != NULL);
    g_mock.app_delete_calls++;
    snprintf(g_mock.last_deleted_app, sizeof(g_mock.last_deleted_app), "%s", path);
}

void archive_delete_file(void* context, const char* format, ...) {
    assert(context != NULL);
    assert(format != NULL);
    g_mock.delete_file_calls++;
    va_list args;
    va_start(args, format);
    vsnprintf(g_mock.last_deleted_file, sizeof(g_mock.last_deleted_file), format, args);
    va_end(args);
}

WidgetElement* widget_add_button_element(
    Widget* widget,
    GuiButtonType button_type,
    const char* text,
    ButtonCallback callback,
    void* context) {
    assert(widget != NULL);
    assert(widget->button_count < 4);
    unsigned idx = widget->button_count++;
    widget->button_types[idx] = button_type;
    snprintf(widget->button_texts[idx], sizeof(widget->button_texts[idx]), "%s", text);
    widget->button_cbs[idx] = callback;
    widget->button_ctxs[idx] = context;
    return NULL;
}

WidgetElement* widget_add_text_box_element(
    Widget* widget,
    uint8_t x,
    uint8_t y,
    uint8_t width,
    uint8_t height,
    Align horizontal,
    Align vertical,
    const char* text,
    bool strip_to_dots) {
    assert(widget != NULL);
    assert(text != NULL);
    widget->text_box_count++;
    widget->tb_x = x;
    widget->tb_y = y;
    widget->tb_width = width;
    widget->tb_height = height;
    widget->tb_h_align = horizontal;
    widget->tb_v_align = vertical;
    widget->tb_strip_to_dots = strip_to_dots;
    snprintf(widget->tb_text, sizeof(widget->tb_text), "%s", text);
    return NULL;
}

void widget_reset(Widget* widget) {
    assert(widget != NULL);
    widget->reset_count++;
}

void view_dispatcher_send_custom_event(ViewDispatcher* view_dispatcher, uint32_t event) {
    assert(view_dispatcher != NULL);
    view_dispatcher->custom_event_count++;
    view_dispatcher->last_custom_event = event;
}

void view_dispatcher_switch_to_view(ViewDispatcher* view_dispatcher, uint32_t view_id) {
    assert(view_dispatcher != NULL);
    view_dispatcher->switch_count++;
    view_dispatcher->last_view = view_id;
}

bool scene_manager_previous_scene(SceneManager* scene_manager) {
    assert(scene_manager != NULL);
    scene_manager->previous_scene_calls++;
    return true;
}

/* Test cases */

static void test_on_enter_null_current_exits_cleanly(void) {
    ArchiveApp app;
    Widget widget;
    ViewDispatcher vd;
    SceneManager sm;
    reset_mocks(&app, &widget, &vd, &sm);
    g_mock.current_file = NULL;

    archive_scene_delete_on_enter(&app);

    assert(sm.previous_scene_calls == 1);
    assert(widget.button_count == 0);
    assert(widget.text_box_count == 0);
    assert(vd.switch_count == 0);
    printf("PASS test_on_enter_null_current_exits_cleanly\n");
}

static void test_on_enter_short_filename_layout_and_text_store(void) {
    ArchiveApp app;
    Widget widget;
    ViewDispatcher vd;
    SceneManager sm;
    reset_mocks(&app, &widget, &vd, &sm);

    ArchiveFile_t file = {0};
    file.path = furi_string_alloc_set("/ext/subghz/garage_door.sub");
    g_mock.current_file = &file;

    archive_scene_delete_on_enter(&app);

    assert(sm.previous_scene_calls == 0);
    assert(widget.button_count == 2);
    assert(widget.button_types[0] == GuiButtonTypeLeft);
    assert(strcmp(widget.button_texts[0], "Cancel") == 0);
    assert(widget.button_types[1] == GuiButtonTypeRight);
    assert(strcmp(widget.button_texts[1], "Delete") == 0);

    assert(widget.text_box_count == 1);
    assert(widget.tb_x == 0);
    assert(widget.tb_y == 0);
    assert(widget.tb_width == 128);
    assert(widget.tb_height == 52);
    assert(widget.tb_h_align == AlignCenter);
    assert(widget.tb_v_align == AlignCenter);
    assert(widget.tb_strip_to_dots == true);
    assert(strcmp(widget.tb_text, "\e#Delete\e#\ngarage_door.sub?") == 0);

    assert(strcmp(app.text_store, "garage_door") == 0);
    assert(vd.switch_count == 1);
    assert(vd.last_view == ArchiveViewWidget);

    furi_string_free(file.path);
    printf("PASS test_on_enter_short_filename_layout_and_text_store\n");
}

static void test_on_enter_long_and_max_filename_not_truncated(void) {
    ArchiveApp app;
    Widget widget;
    ViewDispatcher vd;
    SceneManager sm;

    /* 1) 100-character filename with shared prefix */
    reset_mocks(&app, &widget, &vd, &sm);
    const char* long_name =
        "shared_prefix_building_north_wing_level_03_conference_room_keycard_backup_2026_12_22_rev04.nfc";
    FuriString* full_path = furi_string_alloc_printf("/ext/nfc/%s", long_name);
    ArchiveFile_t file = {.path = full_path};
    g_mock.current_file = &file;

    archive_scene_delete_on_enter(&app);

    char expected[512];
    snprintf(expected, sizeof(expected), "\e#Delete\e#\n%s?", long_name);
    assert(strcmp(widget.tb_text, expected) == 0);
    assert(widget.tb_height == 52);
    assert(widget.tb_strip_to_dots == true);
    furi_string_free(full_path);

    /* 2) Exact MAX_NAME_LEN (254-byte) filename */
    reset_mocks(&app, &widget, &vd, &sm);
    char max_name[MAX_NAME_LEN + 1];
    memset(max_name, 'a', MAX_NAME_LEN - 4);
    memcpy(max_name + MAX_NAME_LEN - 4, ".sub", 4);
    max_name[MAX_NAME_LEN] = '\0';
    assert(strlen(max_name) == MAX_NAME_LEN);

    full_path = furi_string_alloc_printf("/ext/subghz/%s", max_name);
    file.path = full_path;
    g_mock.current_file = &file;

    archive_scene_delete_on_enter(&app);

    snprintf(expected, sizeof(expected), "\e#Delete\e#\n%s?", max_name);
    assert(strcmp(widget.tb_text, expected) == 0);
    assert(strlen(widget.tb_text) == strlen("\e#Delete\e#\n") + MAX_NAME_LEN + 1);
    furi_string_free(full_path);

    printf("PASS test_on_enter_long_and_max_filename_not_truncated\n");
}

static void test_on_event_delete_file_and_app(void) {
    ArchiveApp app;
    Widget widget;
    ViewDispatcher vd;
    SceneManager sm;

    /* Regular file deletion */
    reset_mocks(&app, &widget, &vd, &sm);
    ArchiveFile_t file = {
        .path = furi_string_alloc_set("/ext/subghz/test.sub"),
        .is_app = false,
    };
    g_mock.current_file = &file;

    SceneManagerEvent ev = {
        .type = SceneManagerEventTypeCustom,
        .event = GuiButtonTypeRight,
    };
    bool consumed = archive_scene_delete_on_event(&app, ev);
    assert(consumed == true);
    assert(g_mock.get_name_calls == 0);
    assert(g_mock.delete_file_calls == 1);
    assert(g_mock.app_delete_calls == 0);
    assert(strcmp(g_mock.last_deleted_file, "/ext/subghz/test.sub") == 0);
    assert(g_mock.loading_show_calls == 1);
    assert(g_mock.loading_hide_calls == 1);
    assert(g_mock.loading_active == false);
    assert(vd.last_view == ArchiveViewStack);
    assert(sm.previous_scene_calls == 1);
    furi_string_free(file.path);

    /* App deletion */
    reset_mocks(&app, &widget, &vd, &sm);
    ArchiveFile_t app_file = {
        .path = furi_string_alloc_set("/ext/apps/Tools/demo.fap"),
        .is_app = true,
    };
    g_mock.current_file = &app_file;

    consumed = archive_scene_delete_on_event(&app, ev);
    assert(consumed == true);
    assert(g_mock.get_name_calls == 0);
    assert(g_mock.app_delete_calls == 1);
    assert(g_mock.delete_file_calls == 0);
    assert(strcmp(g_mock.last_deleted_app, "/ext/apps/Tools/demo.fap") == 0);
    assert(g_mock.loading_show_calls == 1);
    assert(g_mock.loading_hide_calls == 1);
    assert(sm.previous_scene_calls == 1);
    furi_string_free(app_file.path);

    printf("PASS test_on_event_delete_file_and_app\n");
}

static void test_on_event_null_selected_guards(void) {
    ArchiveApp app;
    Widget widget;
    ViewDispatcher vd;
    SceneManager sm;

    /* Delete button when selected is NULL */
    reset_mocks(&app, &widget, &vd, &sm);
    g_mock.current_file = NULL;
    SceneManagerEvent ev_right = {
        .type = SceneManagerEventTypeCustom,
        .event = GuiButtonTypeRight,
    };
    assert(archive_scene_delete_on_event(&app, ev_right) == true);
    assert(g_mock.get_name_calls == 0);
    assert(g_mock.delete_file_calls == 0);
    assert(g_mock.app_delete_calls == 0);
    assert(g_mock.loading_show_calls == 0);
    assert(sm.previous_scene_calls == 1);

    /* Cancel button when selected is NULL */
    reset_mocks(&app, &widget, &vd, &sm);
    g_mock.current_file = NULL;
    SceneManagerEvent ev_left = {
        .type = SceneManagerEventTypeCustom,
        .event = GuiButtonTypeLeft,
    };
    assert(archive_scene_delete_on_event(&app, ev_left) == true);
    assert(g_mock.get_name_calls == 0);
    assert(sm.previous_scene_calls == 1);

    /* Non-custom event when selected is NULL */
    reset_mocks(&app, &widget, &vd, &sm);
    g_mock.current_file = NULL;
    SceneManagerEvent ev_back = {
        .type = SceneManagerEventTypeBack,
        .event = 0,
    };
    assert(archive_scene_delete_on_event(&app, ev_back) == false);
    assert(g_mock.get_name_calls == 0);
    assert(sm.previous_scene_calls == 0);

    printf("PASS test_on_event_null_selected_guards\n");
}

int main(void) {
    test_on_enter_null_current_exits_cleanly();
    test_on_enter_short_filename_layout_and_text_store();
    test_on_enter_long_and_max_filename_not_truncated();
    test_on_event_delete_file_and_app();
    test_on_event_null_selected_guards();
    printf("All archive_scene_delete host tests passed.\n");
    return 0;
}
