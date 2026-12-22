/* Host tests for LfRfidSceneT5577DumpView, LfRfidSceneT5577DumpMode, and
 * LfRfidSceneT5577WriteConfirm scene navigation in both direct-launch and
 * in-app read flows. */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "lfrfid_i.h"

/* --- Mock state --- */
static char g_scroll_text[512];
static const char* g_left_button = NULL;
static const char* g_right_button = NULL;
static int g_green_on_count = 0;
static int g_green_reset_count = 0;
static int g_widget_reset_count = 0;
static int g_submenu_reset_count = 0;
static const char* g_submenu_header = NULL;
static int g_extra_actions_enters = 0;
static int g_read_enters = 0;
static int g_save_name_enters = 0;
static int g_write_enters = 0;
static int g_enter_password_enters = 0;

const NotificationSequence sequence_set_green_255 = {1};
const NotificationSequence sequence_reset_green = {2};

void notification_message_block(NotificationApp* app, const NotificationSequence* seq) {
    (void)app;
    if(seq == &sequence_set_green_255) {
        g_green_on_count++;
    } else if(seq == &sequence_reset_green) {
        g_green_reset_count++;
    }
}

void view_dispatcher_switch_to_view(ViewDispatcher* vd, uint32_t view_id) {
    (void)vd;
    (void)view_id;
}

void view_dispatcher_send_custom_event(ViewDispatcher* vd, uint32_t event) {
    (void)vd;
    (void)event;
}

void widget_add_text_scroll_element(
    Widget* widget,
    uint8_t x,
    uint8_t y,
    uint8_t w,
    uint8_t h,
    const char* text) {
    (void)widget;
    (void)x;
    (void)y;
    (void)w;
    (void)h;
    snprintf(g_scroll_text, sizeof(g_scroll_text), "%s", text);
}

void widget_add_button_element(
    Widget* widget,
    GuiButtonType button_type,
    const char* text,
    ButtonCallback callback,
    void* context) {
    (void)widget;
    (void)callback;
    (void)context;
    if(button_type == GuiButtonTypeLeft) {
        g_left_button = text;
    } else if(button_type == GuiButtonTypeRight) {
        g_right_button = text;
    }
}

void widget_reset(Widget* widget) {
    (void)widget;
    g_left_button = NULL;
    g_right_button = NULL;
    g_scroll_text[0] = '\0';
    g_widget_reset_count++;
}

void submenu_set_header(Submenu* submenu, const char* header) {
    (void)submenu;
    g_submenu_header = header;
}

void submenu_add_item(
    Submenu* submenu,
    const char* label,
    uint32_t index,
    SubmenuItemCallback callback,
    void* context) {
    (void)submenu;
    (void)label;
    (void)index;
    (void)callback;
    (void)context;
}

void submenu_reset(Submenu* submenu) {
    (void)submenu;
    g_submenu_header = NULL;
    g_submenu_reset_count++;
}

void lfrfid_widget_callback(GuiButtonType result, InputType type, void* context) {
    (void)result;
    (void)type;
    (void)context;
}

void lfrfid_t5577_dump_format(const LfRfidT5577Dump* dump, FuriString* out) {
    furi_string_printf(out, "T5577 B0:%08lX", (unsigned long)dump->page[0].block[0]);
}

bool lfrfid_t5577_dump_has_block0(const LfRfidT5577Dump* dump) {
    return (dump->page[0].mask & 0x01U) != 0;
}

uint8_t lfrfid_t5577_dump_valid_block_count(const LfRfidT5577Dump* dump, uint8_t page) {
    (void)dump;
    return page == 0 ? 8 : 4;
}

/* --- Stub handlers for neighbor scenes --- */
static void noop_enter(void* context) {
    (void)context;
}
static bool noop_event(void* context, SceneManagerEvent event) {
    (void)context;
    (void)event;
    return false;
}
static void noop_exit(void* context) {
    (void)context;
}

static void extra_actions_enter(void* context) {
    (void)context;
    g_extra_actions_enters++;
}
static void read_enter(void* context) {
    (void)context;
    g_read_enters++;
}
static void save_name_enter(void* context) {
    (void)context;
    g_save_name_enters++;
}
static void write_enter(void* context) {
    (void)context;
    g_write_enters++;
}
static void enter_password_enter(void* context) {
    (void)context;
    g_enter_password_enters++;
}

/* Production scene declarations */
void lfrfid_scene_t5577_dump_view_on_enter(void* context);
bool lfrfid_scene_t5577_dump_view_on_event(void* context, SceneManagerEvent event);
void lfrfid_scene_t5577_dump_view_on_exit(void* context);

void lfrfid_scene_t5577_dump_mode_on_enter(void* context);
bool lfrfid_scene_t5577_dump_mode_on_event(void* context, SceneManagerEvent event);
void lfrfid_scene_t5577_dump_mode_on_exit(void* context);

void lfrfid_scene_t5577_write_confirm_on_enter(void* context);
bool lfrfid_scene_t5577_write_confirm_on_event(void* context, SceneManagerEvent event);
void lfrfid_scene_t5577_write_confirm_on_exit(void* context);

static void (*const on_enter_handlers[])(void*) = {
    [LfRfidSceneExtraActions] = extra_actions_enter,
    [LfRfidSceneT5577DumpMode] = lfrfid_scene_t5577_dump_mode_on_enter,
    [LfRfidSceneT5577Read] = read_enter,
    [LfRfidSceneT5577DumpView] = lfrfid_scene_t5577_dump_view_on_enter,
    [LfRfidSceneT5577SaveName] = save_name_enter,
    [LfRfidSceneT5577WriteConfirm] = lfrfid_scene_t5577_write_confirm_on_enter,
    [LfRfidSceneT5577Write] = write_enter,
    [LfRfidSceneEnterPassword] = enter_password_enter,
};

static bool (*const on_event_handlers[])(void*, SceneManagerEvent) = {
    [LfRfidSceneExtraActions] = noop_event,
    [LfRfidSceneT5577DumpMode] = lfrfid_scene_t5577_dump_mode_on_event,
    [LfRfidSceneT5577Read] = noop_event,
    [LfRfidSceneT5577DumpView] = lfrfid_scene_t5577_dump_view_on_event,
    [LfRfidSceneT5577SaveName] = noop_event,
    [LfRfidSceneT5577WriteConfirm] = lfrfid_scene_t5577_write_confirm_on_event,
    [LfRfidSceneT5577Write] = noop_event,
    [LfRfidSceneEnterPassword] = noop_event,
};

static void (*const on_exit_handlers[])(void*) = {
    [LfRfidSceneExtraActions] = noop_exit,
    [LfRfidSceneT5577DumpMode] = lfrfid_scene_t5577_dump_mode_on_exit,
    [LfRfidSceneT5577Read] = noop_exit,
    [LfRfidSceneT5577DumpView] = lfrfid_scene_t5577_dump_view_on_exit,
    [LfRfidSceneT5577SaveName] = noop_exit,
    [LfRfidSceneT5577WriteConfirm] = lfrfid_scene_t5577_write_confirm_on_exit,
    [LfRfidSceneT5577Write] = noop_exit,
    [LfRfidSceneEnterPassword] = noop_exit,
};

static const SceneManagerHandlers g_handlers = {
    .on_enter_handlers = on_enter_handlers,
    .on_event_handlers = on_event_handlers,
    .on_exit_handlers = on_exit_handlers,
    .scene_num = LfRfidSceneNum,
};

static void reset_mocks(void) {
    g_scroll_text[0] = '\0';
    g_left_button = NULL;
    g_right_button = NULL;
    g_green_on_count = 0;
    g_green_reset_count = 0;
    g_widget_reset_count = 0;
    g_submenu_reset_count = 0;
    g_submenu_header = NULL;
    g_extra_actions_enters = 0;
    g_read_enters = 0;
    g_save_name_enters = 0;
    g_write_enters = 0;
    g_enter_password_enters = 0;
}

static void test_direct_launch_view_and_clean_back_exit(void) {
    reset_mocks();
    LfRfid app = {0};
    app.file_name = furi_string_alloc_set_str("my_badge");
    app.t5577_dump.page[0].mask = 0xFFU;
    app.t5577_dump.page[0].block[0] = 0x00148040U;
    app.scene_manager = scene_manager_alloc(&g_handlers, &app);

    scene_manager_next_scene(app.scene_manager, LfRfidSceneT5577DumpView);
    assert(strstr(g_scroll_text, "00148040") != NULL);
    assert(g_left_button == NULL);
    assert(g_right_button != NULL && strcmp(g_right_button, "Write") == 0);
    assert(g_green_on_count == 0);

    /* Pressing Back exits cleanly (returns false, calls on_exit) */
    bool stayed = scene_manager_handle_back_event(app.scene_manager);
    assert(!stayed);
    assert(g_widget_reset_count == 1);
    assert(g_green_reset_count == 1);

    scene_manager_free(app.scene_manager);
    furi_string_free(app.file_name);
    puts("PASS test_direct_launch_view_and_clean_back_exit");
}

static void test_direct_launch_write_and_cancel_navigation(void) {
    reset_mocks();
    LfRfid app = {0};
    app.file_name = furi_string_alloc_set_str("my_badge");
    app.t5577_dump.page[0].mask = 0xFFU;
    app.t5577_dump.page[0].block[0] = 0x00148040U;
    app.scene_manager = scene_manager_alloc(&g_handlers, &app);

    scene_manager_next_scene(app.scene_manager, LfRfidSceneT5577DumpView);

    /* Press Right ("Write") -> opens T5577DumpMode in write mode */
    assert(scene_manager_handle_custom_event(app.scene_manager, GuiButtonTypeRight));
    assert(app.t5577_dump_is_write == true);
    assert(scene_manager_get_current_scene(app.scene_manager) == LfRfidSceneT5577DumpMode);
    assert(g_submenu_header != NULL && strcmp(g_submenu_header, "Write T5577 Dump") == 0);

    /* Back from T5577DumpMode returns to T5577DumpView */
    assert(scene_manager_handle_back_event(app.scene_manager));
    assert(scene_manager_get_current_scene(app.scene_manager) == LfRfidSceneT5577DumpView);
    assert(g_right_button != NULL && strcmp(g_right_button, "Write") == 0);

    /* Go Write -> Without Password -> WriteConfirm -> Cancel returns to the mode menu, then Back to
     * T5577DumpView */
    assert(scene_manager_handle_custom_event(app.scene_manager, GuiButtonTypeRight));
    assert(scene_manager_handle_custom_event(app.scene_manager, 0)); // T5577DumpModeNoPass
    assert(scene_manager_get_current_scene(app.scene_manager) == LfRfidSceneT5577WriteConfirm);
    assert(strstr(g_scroll_text, "my_badge") != NULL);
    assert(scene_manager_handle_custom_event(app.scene_manager, GuiButtonTypeLeft)); // Cancel
    assert(scene_manager_get_current_scene(app.scene_manager) == LfRfidSceneT5577DumpMode);
    assert(scene_manager_handle_back_event(app.scene_manager));
    assert(scene_manager_get_current_scene(app.scene_manager) == LfRfidSceneT5577DumpView);

    /* Back from T5577DumpView still exits cleanly */
    assert(!scene_manager_handle_back_event(app.scene_manager));

    scene_manager_free(app.scene_manager);
    furi_string_free(app.file_name);
    puts("PASS test_direct_launch_write_and_cancel_navigation");
}

static void test_in_app_read_flow_preserves_retry_save_and_back(void) {
    reset_mocks();
    LfRfid app = {0};
    app.file_name = furi_string_alloc();
    app.t5577_dump.page[0].mask = 0xFFU;
    app.t5577_dump.page[0].block[0] = 0xDEADBEEFU;
    app.scene_manager = scene_manager_alloc(&g_handlers, &app);

    scene_manager_next_scene(app.scene_manager, LfRfidSceneExtraActions);
    scene_manager_next_scene(app.scene_manager, LfRfidSceneT5577DumpMode);
    scene_manager_next_scene(app.scene_manager, LfRfidSceneT5577Read);
    scene_manager_next_scene(app.scene_manager, LfRfidSceneT5577DumpView);

    assert(g_left_button != NULL && strcmp(g_left_button, "Retry") == 0);
    assert(g_right_button != NULL && strcmp(g_right_button, "Save") == 0);
    assert(g_green_on_count == 1);

    /* Press Save -> LfRfidSceneT5577SaveName */
    assert(scene_manager_handle_custom_event(app.scene_manager, GuiButtonTypeRight));
    assert(scene_manager_get_current_scene(app.scene_manager) == LfRfidSceneT5577SaveName);
    assert(g_save_name_enters == 1);

    /* Back to DumpView, then Back returns to ExtraActions */
    assert(scene_manager_previous_scene(app.scene_manager));
    assert(scene_manager_get_current_scene(app.scene_manager) == LfRfidSceneT5577DumpView);
    assert(scene_manager_handle_back_event(app.scene_manager));
    assert(scene_manager_get_current_scene(app.scene_manager) == LfRfidSceneExtraActions);
    assert(g_extra_actions_enters == 2);

    scene_manager_free(app.scene_manager);
    furi_string_free(app.file_name);
    puts("PASS test_in_app_read_flow_preserves_retry_save_and_back");
}

int main(void) {
    test_direct_launch_view_and_clean_back_exit();
    test_direct_launch_write_and_cancel_navigation();
    test_in_app_read_flow_preserves_retry_save_and_back();
    puts("All archive_t5577_launch (scenes) host tests passed.");
    return 0;
}
