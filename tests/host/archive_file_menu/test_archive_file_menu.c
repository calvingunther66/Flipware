/* Host tests for archive_show_file_menu in archive_browser.c:
 * Verifies that archive_is_favorite runs outside the ArchiveBrowserViewModel
 * mutex, preserving menu state, favorite labels, fallback behavior, and
 * concurrent update safety without memory leaks. */

#include <assert.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <archive/helpers/archive_browser.h>
#include <archive/views/archive_browser_view.h>

/* --- Global mock state --- */

struct View {
    ArchiveBrowserViewModel model;
};

static struct View g_view;
static ArchiveBrowserView g_browser;

static bool g_model_locked = false;
static int g_lock_count = 0;
static bool g_commit_updates[16];
static int g_commit_count = 0;

static int g_scroll_arm_count = 0;

static int g_is_fav_calls = 0;
static bool g_is_fav_called_while_locked = false;
static char g_last_fav_query[256];
static bool g_fav_return_value = false;

typedef void (*FavHookFn)(void);
static FavHookFn g_fav_hook = NULL;

MomentumSettings momentum_settings = {0};

/* --- Mock implementations --- */

void* view_get_model(View* view) {
    assert(view == &g_view);
    assert(!g_model_locked);
    g_model_locked = true;
    g_lock_count++;
    return &view->model;
}

void view_commit_model(View* view, bool update) {
    assert(view == &g_view);
    assert(g_model_locked);
    assert(g_commit_count < (int)(sizeof(g_commit_updates) / sizeof(g_commit_updates[0])));
    g_commit_updates[g_commit_count++] = update;
    g_model_locked = false;
}

void view_scroll_timer_arm(ViewScrollTimer* scroll) {
    assert(scroll == &g_browser.scroll);
    assert(!g_model_locked);
    g_scroll_arm_count++;
}

bool archive_is_favorite(const char* format, ...) {
    g_is_fav_calls++;
    if(g_model_locked) {
        g_is_fav_called_while_locked = true;
    }

    va_list args;
    va_start(args, format);
    vsnprintf(g_last_fav_query, sizeof(g_last_fav_query), format, args);
    va_end(args);

    if(g_fav_hook) {
        g_fav_hook();
    }

    return g_fav_return_value;
}

/* --- Helpers --- */

static void reset_test_state(void) {
    if(g_browser.path) {
        furi_string_free(g_browser.path);
    }
    if(g_browser.resume_name) {
        furi_string_free(g_browser.resume_name);
    }

    memset(&g_view, 0, sizeof(g_view));
    files_array_init(g_view.model.files);
    menu_array_init(g_view.model.context_menu);

    memset(&g_browser, 0, sizeof(g_browser));
    g_browser.view = &g_view;
    g_browser.path = furi_string_alloc();
    g_browser.resume_name = furi_string_alloc();

    g_model_locked = false;
    g_lock_count = 0;
    g_commit_count = 0;
    memset(g_commit_updates, 0, sizeof(g_commit_updates));
    g_scroll_arm_count = 0;
    g_is_fav_calls = 0;
    g_is_fav_called_while_locked = false;
    g_last_fav_query[0] = '\0';
    g_fav_return_value = false;
    g_fav_hook = NULL;
}

static void cleanup_test_state(void) {
    files_array_clear(g_view.model.files);
    menu_array_clear(g_view.model.context_menu);
    if(g_browser.path) {
        furi_string_free(g_browser.path);
        g_browser.path = NULL;
    }
    if(g_browser.resume_name) {
        furi_string_free(g_browser.resume_name);
        g_browser.resume_name = NULL;
    }
}

static void add_item(const char* path, ArchiveFileTypeEnum type, bool initial_fav) {
    ArchiveFile_t item;
    ArchiveFile_t_init(&item);
    furi_string_set_str(item.path, path);
    item.type = type;
    item.fav = initial_fav;
    files_array_push_back(g_view.model.files, item);
    ArchiveFile_t_clear(&item);
    g_view.model.item_cnt = (uint32_t)files_array_size(g_view.model.files);
}

/* --- Hooks for concurrent modification tests --- */

static void hook_replace_selected_path(void) {
    /* Simulate a background reload/sort replacing the selected item while unlocked */
    assert(!g_model_locked);
    ArchiveFile_t* item = files_array_get(g_view.model.files, 0);
    furi_string_set_str(item->path, "/ext/nfc/other_card.nfc");
    item->fav = false;
}

static void hook_clear_files_array(void) {
    /* Simulate a background reload clearing the file list while unlocked */
    assert(!g_model_locked);
    files_array_reset(g_view.model.files);
    g_view.model.item_cnt = 0;
}

/* --- Test cases --- */

static void test_regular_file_favorite_outside_mutex(void) {
    reset_test_state();
    add_item("/ext/nfc/door.nfc", ArchiveFileTypeNFC, false);
    g_view.model.item_idx = 0;
    g_view.model.array_offset = 0;
    g_fav_return_value = true;

    archive_show_file_menu(&g_browser, true, false);

    assert(!g_model_locked);
    assert(g_is_fav_calls == 1);
    assert(!g_is_fav_called_while_locked);
    assert(strcmp(g_last_fav_query, "/ext/nfc/door.nfc") == 0);
    assert(g_lock_count == 2);
    assert(g_commit_count == 2);
    assert(g_commit_updates[0] == false);
    assert(g_commit_updates[1] == true);
    assert(g_scroll_arm_count == 0);

    ArchiveFile_t* selected = files_array_get(g_view.model.files, 0);
    assert(selected->fav == true);
    assert(g_view.model.menu == true);
    assert(g_view.model.menu_idx == 0);
    assert(g_view.model.menu_manage == false);
    assert(g_view.model.menu_can_switch == true);

    /* Now verify non-favorite clears selected->fav and manage=true propagates */
    g_fav_return_value = false;
    archive_show_file_menu(&g_browser, true, true);
    assert(!g_is_fav_called_while_locked);
    assert(selected->fav == false);
    assert(g_view.model.menu == true);
    assert(g_view.model.menu_manage == true);
    assert(g_view.model.menu_can_switch == true);

    cleanup_test_state();
    puts("PASS test_regular_file_favorite_outside_mutex");
}

static void test_nonzero_array_offset(void) {
    reset_test_state();
    add_item("/ext/subghz/a.sub", ArchiveFileTypeSubGhz, false);
    add_item("/ext/subghz/b.sub", ArchiveFileTypeSubGhz, false);
    g_view.model.array_offset = 10;
    g_view.model.item_idx = 11;
    g_view.model.item_cnt = 12;
    g_fav_return_value = true;

    archive_show_file_menu(&g_browser, true, false);

    assert(!g_is_fav_called_while_locked);
    assert(g_is_fav_calls == 1);
    assert(strcmp(g_last_fav_query, "/ext/subghz/b.sub") == 0);
    assert(files_array_get(g_view.model.files, 0)->fav == false);
    assert(files_array_get(g_view.model.files, 1)->fav == true);

    cleanup_test_state();
    puts("PASS test_nonzero_array_offset");
}

static void test_search_and_setting_rules(void) {
    /* 1. Search trigger entry */
    reset_test_state();
    add_item("/app:search/Search for files", ArchiveFileTypeSearch, false);
    g_view.model.item_idx = 0;

    archive_show_file_menu(&g_browser, true, true);

    assert(!g_is_fav_called_while_locked);
    assert(g_view.model.menu == true);
    assert(g_view.model.menu_manage == false);
    assert(g_view.model.menu_can_switch == false);
    cleanup_test_state();

    /* 2. Other search entry suppresses menu */
    reset_test_state();
    add_item("/app:search/Searching...", ArchiveFileTypeSearch, false);
    g_view.model.item_idx = 0;

    archive_show_file_menu(&g_browser, true, false);

    assert(!g_is_fav_called_while_locked);
    assert(g_view.model.menu == false);
    cleanup_test_state();

    /* 3. Setting entry disables manage and switch */
    reset_test_state();
    add_item("/app:settings/item", ArchiveFileTypeSetting, false);
    g_view.model.item_idx = 0;

    archive_show_file_menu(&g_browser, true, true);

    assert(!g_is_fav_called_while_locked);
    assert(g_view.model.menu == true);
    assert(g_view.model.menu_manage == false);
    assert(g_view.model.menu_can_switch == false);
    cleanup_test_state();

    puts("PASS test_search_and_setting_rules");
}

static void test_empty_folder_skips_favorites_scan(void) {
    reset_test_state();
    g_view.model.item_idx = 0;
    g_view.model.array_offset = 0;

    archive_show_file_menu(&g_browser, true, false);

    assert(!g_model_locked);
    assert(g_is_fav_calls == 0);
    assert(g_view.model.menu == true);
    assert(g_view.model.menu_manage == true);
    assert(g_view.model.menu_can_switch == false);

    cleanup_test_state();
    puts("PASS test_empty_folder_skips_favorites_scan");
}

static void test_concurrent_path_change_skips_stale_fav(void) {
    reset_test_state();
    add_item("/ext/nfc/fav_card.nfc", ArchiveFileTypeNFC, false);
    g_view.model.item_idx = 0;
    g_fav_return_value = true;
    g_fav_hook = hook_replace_selected_path;

    archive_show_file_menu(&g_browser, true, false);

    assert(!g_model_locked);
    assert(g_is_fav_calls == 1);
    assert(!g_is_fav_called_while_locked);
    /* The item changed while unlocked, so stale is_fav=true must NOT be applied */
    ArchiveFile_t* selected = files_array_get(g_view.model.files, 0);
    assert(strcmp(furi_string_get_cstr(selected->path), "/ext/nfc/other_card.nfc") == 0);
    assert(selected->fav == false);
    assert(g_view.model.menu == true);

    cleanup_test_state();
    puts("PASS test_concurrent_path_change_skips_stale_fav");
}

static void test_concurrent_clear_falls_back_cleanly(void) {
    reset_test_state();
    add_item("/ext/nfc/fav_card.nfc", ArchiveFileTypeNFC, false);
    g_view.model.item_idx = 0;
    g_fav_return_value = true;
    g_fav_hook = hook_clear_files_array;

    archive_show_file_menu(&g_browser, true, false);

    assert(!g_model_locked);
    assert(g_is_fav_calls == 1);
    assert(!g_is_fav_called_while_locked);
    assert(g_view.model.menu == true);
    assert(g_view.model.menu_manage == true);
    assert(g_view.model.menu_can_switch == false);

    cleanup_test_state();
    puts("PASS test_concurrent_clear_falls_back_cleanly");
}

static void test_close_menu_skips_first_lock_and_fav_scan(void) {
    reset_test_state();
    add_item("/ext/nfc/door.nfc", ArchiveFileTypeNFC, true);
    g_view.model.menu = true;
    g_view.model.menu_idx = 2;
    g_view.model.scroll_counter = 5;

    archive_show_file_menu(&g_browser, false, false);

    assert(!g_model_locked);
    assert(g_is_fav_calls == 0);
    assert(g_lock_count == 1);
    assert(g_commit_count == 1);
    assert(g_commit_updates[0] == true);
    assert(g_scroll_arm_count == 1);
    assert(g_view.model.menu == false);
    assert(g_view.model.menu_idx == 0);
    assert(g_view.model.scroll_counter == 0);

    cleanup_test_state();
    puts("PASS test_close_menu_skips_first_lock_and_fav_scan");
}

int main(void) {
    test_regular_file_favorite_outside_mutex();
    test_nonzero_array_offset();
    test_search_and_setting_rules();
    test_empty_folder_skips_favorites_scan();
    test_concurrent_path_change_skips_stale_fav();
    test_concurrent_clear_falls_back_cleanly();
    test_close_menu_skips_first_lock_and_fav_scan();
    puts("All archive_file_menu host tests passed.");
    return 0;
}
