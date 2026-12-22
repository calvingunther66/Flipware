/* Host tests and benchmark for Archive shallow move/swap hooks,
 * files_array_push_move, and selected FuriString cleanup in archive_files.h
 * and archive_browser.c. */

#define _POSIX_C_SOURCE 200809L

#include <assert.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef WRAP_ALLOCATORS
extern void* __real_malloc(size_t size);
extern void* __real_calloc(size_t nmemb, size_t size);
extern void* __real_realloc(void* ptr, size_t size);
extern void __real_free(void* ptr);

static bool g_count_allocs = false;
static uint64_t g_alloc_count = 0;
static uint64_t g_free_count = 0;

void* __wrap_malloc(size_t size) {
    if(g_count_allocs) {
        g_alloc_count++;
    }
    return __real_malloc(size);
}

void* __wrap_calloc(size_t nmemb, size_t size) {
    if(g_count_allocs) {
        g_alloc_count++;
    }
    return __real_calloc(nmemb, size);
}

void* __wrap_realloc(void* ptr, size_t size) {
    if(g_count_allocs) {
        g_alloc_count++;
    }
    return __real_realloc(ptr, size);
}

void __wrap_free(void* ptr) {
    if(g_count_allocs && ptr != NULL) {
        g_free_count++;
    }
    __real_free(ptr);
}

static void reset_alloc_counters(void) {
    g_alloc_count = 0;
    g_free_count = 0;
}
#endif

/* Include the real production source so static callbacks are tested directly. */
#include "applications/main/archive/helpers/archive_browser.c"

/* --- Stubs for ArchiveBrowser dependencies --- */

struct View {
    ArchiveBrowserViewModel model;
    bool locked;
};

static struct View g_view;
static ArchiveBrowserView g_browser;
static int g_dummy_storage;

MomentumSettings momentum_settings = {.sort_dirs_first = true};

void* view_get_model(View* view) {
    assert(!view->locked);
    view->locked = true;
    return &view->model;
}

void view_commit_model(View* view, bool update) {
    (void)update;
    assert(view->locked);
    view->locked = false;
}

void view_scroll_timer_arm(ViewScrollTimer* scroll) {
    (void)scroll;
}

void* furi_record_open(const char* name) {
    (void)name;
    return &g_dummy_storage;
}

void furi_record_close(const char* name) {
    (void)name;
}

bool flipper_application_load_name_and_icon(
    FuriString* path,
    Storage* storage,
    uint8_t** icon_ptr,
    FuriString* item_name) {
    (void)storage;
    const char* cstr = furi_string_get_cstr(path);
    const char* slash = strrchr(cstr, '/');
    const char* base = slash ? slash + 1 : cstr;
    memset(*icon_ptr, (uint8_t)(0x50 + (base[0] & 0x1F)), FAP_MANIFEST_MAX_ICON_SIZE);
    furi_string_printf(item_name, "App_%s", base);
    return true;
}

void archive_set_file_type(ArchiveFile_t* file, const char* path, bool is_folder, bool is_app) {
    (void)path;
    if(is_folder) {
        file->type = ArchiveFileTypeFolder;
    } else if(is_app || furi_string_end_with_str(file->path, ".fap")) {
        file->type = ArchiveFileTypeApplication;
        file->is_app = is_app;
    } else {
        file->type = ArchiveFileTypeSubGhz;
    }
}

bool archive_get_items(void* context, const char* path) {
    (void)context;
    (void)path;
    return true;
}

bool archive_is_favorite(const char* format, ...) {
    (void)format;
    return false;
}

bool archive_favorites_delete(const char* format, ...) {
    (void)format;
    return true;
}

bool archive_favorites_rename(const char* src, const char* dst) {
    (void)src;
    (void)dst;
    return true;
}

void archive_favorites_move_to_index(uint16_t old_idx, uint16_t new_idx) {
    (void)old_idx;
    (void)new_idx;
}

BrowserWorker* file_browser_worker_alloc(
    FuriString* path,
    const char* base_path,
    const char* ext_filter,
    bool skip_assets,
    bool hide_dot_files) {
    (void)path;
    (void)base_path;
    (void)ext_filter;
    (void)skip_assets;
    (void)hide_dot_files;
    return NULL;
}

void file_browser_worker_set_callback_context(BrowserWorker* browser, void* context) {
    (void)browser;
    (void)context;
}

void file_browser_worker_set_folder_callback(
    BrowserWorker* browser,
    BrowserWorkerFolderOpenCallback cb) {
    (void)browser;
    (void)cb;
}

void file_browser_worker_set_list_callback(
    BrowserWorker* browser,
    BrowserWorkerListLoadCallback cb) {
    (void)browser;
    (void)cb;
}

void file_browser_worker_set_item_callback(
    BrowserWorker* browser,
    BrowserWorkerListItemCallback cb) {
    (void)browser;
    (void)cb;
}

void file_browser_worker_set_long_load_callback(
    BrowserWorker* browser,
    BrowserWorkerLongLoadCallback cb) {
    (void)browser;
    (void)cb;
}

void file_browser_worker_set_config(
    BrowserWorker* browser,
    FuriString* path,
    const char* ext_filter,
    bool skip_assets,
    bool hide_dot_files) {
    (void)browser;
    (void)path;
    (void)ext_filter;
    (void)skip_assets;
    (void)hide_dot_files;
}

void file_browser_worker_load(BrowserWorker* browser, uint32_t offset, uint32_t count) {
    (void)browser;
    (void)offset;
    (void)count;
}

void file_browser_worker_folder_enter(BrowserWorker* browser, FuriString* path, int32_t item_idx) {
    (void)browser;
    (void)path;
    (void)item_idx;
}

void file_browser_worker_folder_exit(BrowserWorker* browser) {
    (void)browser;
}

void file_browser_worker_folder_refresh(BrowserWorker* browser, int32_t item_idx) {
    (void)browser;
    (void)item_idx;
}

void file_browser_worker_folder_refresh_sel(BrowserWorker* browser, const char* item_name) {
    (void)browser;
    (void)item_name;
}

const char* file_browser_worker_get_filter_ext(BrowserWorker* browser) {
    (void)browser;
    return "*";
}

void file_browser_worker_set_filter_ext(
    BrowserWorker* browser,
    FuriString* path,
    const char* ext_filter) {
    (void)browser;
    (void)path;
    (void)ext_filter;
}

/* --- Helpers --- */

static void reset_archive_state(void) {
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
    g_browser.path = furi_string_alloc_set_str("/ext/apps");
    g_browser.resume_name = furi_string_alloc();
    g_view.model.tab_idx = ArchiveTabBrowser;
}

static void cleanup_archive_state(void) {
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

static ArchiveFile_t make_archive_file(
    const char* path,
    const char* custom_name,
    ArchiveFileTypeEnum type,
    uint8_t icon_byte,
    bool fav,
    bool is_app) {
    ArchiveFile_t item;
    item.path = furi_string_alloc_set_str(path);
    item.custom_name = furi_string_alloc_set_str(custom_name);
    item.type = type;
    item.fav = fav;
    item.is_app = is_app;
    if(icon_byte != 0) {
        item.custom_icon_data = malloc(FAP_MANIFEST_MAX_ICON_SIZE);
        memset(item.custom_icon_data, icon_byte, FAP_MANIFEST_MAX_ICON_SIZE);
    } else {
        item.custom_icon_data = NULL;
    }
    return item;
}

/* --- Unit Tests --- */

static void test_archive_file_move_swap_hooks(void) {
    /* 1. INIT_MOVE transfers pointers and nulls source */
    ArchiveFile_t src = make_archive_file(
        "/ext/apps/a.fap", "AlphaApp", ArchiveFileTypeApplication, 0xAB, true, true);
    FuriString* orig_path = src.path;
    FuriString* orig_cname = src.custom_name;
    uint8_t* orig_icon = src.custom_icon_data;

    ArchiveFile_t dst;
#ifdef WRAP_ALLOCATORS
    reset_alloc_counters();
    g_count_allocs = true;
#endif
    ArchiveFile_t_init_move(&dst, &src);
#ifdef WRAP_ALLOCATORS
    g_count_allocs = false;
    assert(g_alloc_count == 0);
    assert(g_free_count == 0);
#endif
    assert(dst.path == orig_path);
    assert(dst.custom_name == orig_cname);
    assert(dst.custom_icon_data == orig_icon);
    assert(dst.type == ArchiveFileTypeApplication);
    assert(dst.fav == true);
    assert(dst.is_app == true);
    assert(src.path == NULL);
    assert(src.custom_name == NULL);
    assert(src.custom_icon_data == NULL);

    /* 2. MOVE clears destination before taking ownership */
    ArchiveFile_t overwrite = make_archive_file(
        "/ext/apps/b.fap", "BetaApp", ArchiveFileTypeApplication, 0xCD, false, true);
    FuriString* beta_path = overwrite.path;
    FuriString* beta_cname = overwrite.custom_name;
    uint8_t* beta_icon = overwrite.custom_icon_data;

#ifdef WRAP_ALLOCATORS
    reset_alloc_counters();
    g_count_allocs = true;
#endif
    ArchiveFile_t_move(&dst, &overwrite);
#ifdef WRAP_ALLOCATORS
    g_count_allocs = false;
    assert(g_alloc_count == 0);
    assert(g_free_count > 0);
#endif
    assert(dst.path == beta_path);
    assert(dst.custom_name == beta_cname);
    assert(dst.custom_icon_data == beta_icon);
    assert(dst.custom_icon_data[0] == 0xCD);
    assert(dst.fav == false);
    assert(overwrite.path == NULL);
    assert(overwrite.custom_name == NULL);
    assert(overwrite.custom_icon_data == NULL);

    /* 3. Self-move is a safe no-op */
#ifdef WRAP_ALLOCATORS
    reset_alloc_counters();
    g_count_allocs = true;
#endif
    ArchiveFile_t_move(&dst, &dst);
#ifdef WRAP_ALLOCATORS
    g_count_allocs = false;
    assert(g_alloc_count == 0);
    assert(g_free_count == 0);
#endif
    assert(dst.path == beta_path);

    /* 4. SWAP exchanges all fields in place with zero allocations */
    ArchiveFile_t folder =
        make_archive_file("/ext/apps/Folder", "", ArchiveFileTypeFolder, 0, false, false);
    FuriString* folder_path = folder.path;

#ifdef WRAP_ALLOCATORS
    reset_alloc_counters();
    g_count_allocs = true;
#endif
    ArchiveFile_t_swap(&dst, &folder);
#ifdef WRAP_ALLOCATORS
    g_count_allocs = false;
    assert(g_alloc_count == 0);
    assert(g_free_count == 0);
#endif
    assert(dst.path == folder_path);
    assert(dst.type == ArchiveFileTypeFolder);
    assert(dst.custom_icon_data == NULL);
    assert(folder.path == beta_path);
    assert(folder.custom_icon_data == beta_icon);
    assert(folder.type == ArchiveFileTypeApplication);

    /* 5. files_array_push_move and files_array_swap_at perform zero allocations */
    files_array_t arr;
    files_array_init(arr);
    files_array_reserve(arr, 4);

#ifdef WRAP_ALLOCATORS
    reset_alloc_counters();
    g_count_allocs = true;
#endif
    files_array_push_move(arr, &dst);
    files_array_push_move(arr, &folder);
    files_array_swap_at(arr, 0, 1);
    files_array_swap_at(arr, 0, 0);
#ifdef WRAP_ALLOCATORS
    g_count_allocs = false;
    assert(g_alloc_count == 0);
    assert(g_free_count == 0);
#endif
    assert(files_array_get(arr, 0)->path == beta_path);
    assert(files_array_get(arr, 1)->path == folder_path);

    files_array_clear(arr);
    puts("PASS test_archive_file_move_swap_hooks");
}

static void run_archive_directory_open(bool sort_dirs_first, int repeat_count) {
    momentum_settings.sort_dirs_first = sort_dirs_first;
    reset_archive_state();

    const uint32_t item_cnt = BROWSER_SORT_THRESHOLD;
    const int32_t preselected_idx = 113;

    FuriString* item_path = furi_string_alloc();
    char expected_selected_path[128];

    for(int run = 0; run < repeat_count; run++) {
        archive_folder_open_cb(&g_browser, item_cnt, preselected_idx, false);
        archive_list_load_cb(&g_browser, 0);

        for(uint32_t i = 0; i < item_cnt; i++) {
            uint32_t v = (i * 83u + (uint32_t)run * 23u + 7u) % item_cnt;
            bool is_folder = (v % 5u) == 0u;
            if(is_folder) {
                furi_string_printf(item_path, "/ext/apps/Dir_%03u", v);
            } else if((v % 3u) == 0u) {
                furi_string_printf(item_path, "/ext/apps/Tool_%03u.fap", v);
            } else {
                furi_string_printf(item_path, "/ext/apps/sig_%03u.sub", v);
            }
            if((int32_t)i == preselected_idx) {
                snprintf(
                    expected_selected_path,
                    sizeof(expected_selected_path),
                    "%s",
                    furi_string_get_cstr(item_path));
            }
            archive_list_item_cb(&g_browser, item_path, is_folder, false);
        }

        /* Final callback sorts, restores item_idx, and frees selected */
        archive_list_item_cb(&g_browser, NULL, false, true);

        assert(files_array_size(g_view.model.files) == item_cnt);

        /* Verify exact sort order */
        for(size_t i = 0; i + 1 < files_array_size(g_view.model.files); i++) {
            const ArchiveFile_t* a = files_array_get(g_view.model.files, i);
            const ArchiveFile_t* b = files_array_get(g_view.model.files, i + 1);
            assert(ArchiveFile_t_cmp(a, b) <= 0);
        }

        /* Verify selected item index was preserved */
        assert(g_view.model.item_idx >= 0);
        assert((size_t)g_view.model.item_idx < files_array_size(g_view.model.files));
        assert(
            strcmp(
                furi_string_get_cstr(
                    files_array_get(g_view.model.files, g_view.model.item_idx)->path),
                expected_selected_path) == 0);

        /* Verify .fap custom icon integrity */
        size_t fap_icons = 0;
        for(size_t i = 0; i < files_array_size(g_view.model.files); i++) {
            const ArchiveFile_t* f = files_array_get(g_view.model.files, i);
            if(f->type == ArchiveFileTypeApplication) {
                assert(f->custom_icon_data != NULL);
                const char* slash = strrchr(furi_string_get_cstr(f->path), '/');
                uint8_t expected_byte = (uint8_t)(0x50 + ((slash ? slash[1] : 'T') & 0x1F));
                assert(f->custom_icon_data[0] == expected_byte);
                assert(f->custom_icon_data[FAP_MANIFEST_MAX_ICON_SIZE - 1] == expected_byte);
                fap_icons++;
            }
        }
        assert(fap_icons > 0);
    }

    /* Also exercise archive_file_array_swap (adjacent + wrap-around) */
    g_view.model.item_idx = 0;
    archive_file_array_swap(&g_browser, -1);
    g_view.model.item_idx = (int32_t)files_array_size(g_view.model.files) - 1;
    archive_file_array_swap(&g_browser, 1);
    g_view.model.item_idx = 1;
    archive_file_array_swap(&g_browser, 1);

    furi_string_free(item_path);
    cleanup_archive_state();
}

static void test_archive_list_load_sort_and_selected_leak(void) {
    run_archive_directory_open(true, 5);
    run_archive_directory_open(false, 5);
    puts("PASS test_archive_list_load_sort_and_selected_leak");
}

static void test_archive_sort_zero_allocs(void) {
    momentum_settings.sort_dirs_first = true;
    files_array_t files;
    files_array_init(files);
    files_array_reserve(files, BROWSER_SORT_THRESHOLD);

    for(uint32_t i = 0; i < BROWSER_SORT_THRESHOLD; i++) {
        uint32_t v = (i * 97u + 31u) % BROWSER_SORT_THRESHOLD;
        char path[64];
        char cname[64];
        bool is_folder = (v % 5u) == 0u;
        snprintf(path, sizeof(path), "/ext/apps/item_%03u", v);
        snprintf(cname, sizeof(cname), (v % 3u == 0u) ? "App_%03u" : "", v);
        ArchiveFile_t item = make_archive_file(
            path,
            cname,
            is_folder ? ArchiveFileTypeFolder : ArchiveFileTypeApplication,
            is_folder ? 0 : 0x77,
            false,
            false);
        files_array_push_move(files, &item);
    }

#ifdef WRAP_ALLOCATORS
    reset_alloc_counters();
    g_count_allocs = true;
#endif
    files_array_sort(files);
#ifdef WRAP_ALLOCATORS
    g_count_allocs = false;
    assert(g_alloc_count == 0);
    assert(g_free_count == 0);
#endif

    for(size_t i = 0; i + 1 < files_array_size(files); i++) {
        assert(ArchiveFile_t_cmp(files_array_get(files, i), files_array_get(files, i + 1)) <= 0);
    }

    files_array_clear(files);
    puts("PASS test_archive_sort_zero_allocs");
}

#ifdef WRAP_ALLOCATORS
static uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static void legacy_deep_swap(ArchiveFile_t* a, ArchiveFile_t* b) {
    ArchiveFile_t tmp;
    ArchiveFile_t_init_set(&tmp, a);
    ArchiveFile_t_set(a, b);
    ArchiveFile_t_set(b, &tmp);
    ArchiveFile_t_clear(&tmp);
}

static void legacy_quicksort_rec(ArchiveFile_t* arr, int left, int right) {
    if(left >= right) return;
    int i = left, j = right;
    ArchiveFile_t pivot;
    ArchiveFile_t_init_set(&pivot, &arr[(left + right) / 2]);
    while(i <= j) {
        while(ArchiveFile_t_cmp(&arr[i], &pivot) < 0)
            i++;
        while(ArchiveFile_t_cmp(&arr[j], &pivot) > 0)
            j--;
        if(i <= j) {
            if(i != j) legacy_deep_swap(&arr[i], &arr[j]);
            i++;
            j--;
        }
    }
    ArchiveFile_t_clear(&pivot);
    if(left < j) legacy_quicksort_rec(arr, left, j);
    if(i < right) legacy_quicksort_rec(arr, i, right);
}

static void bench_archive_220_items(void) {
    const int iters = 50;
    momentum_settings.sort_dirs_first = true;

    uint64_t before_load_allocs = 0, before_sort_allocs = 0;
    uint64_t after_load_allocs = 0, after_sort_allocs = 0;
    uint64_t before_sort_ns = 0, after_sort_ns = 0;

    for(int iter = 0; iter < iters; iter++) {
        /* BEFORE: push_back + clear, deep-copy sort */
        files_array_t before_arr;
        files_array_init(before_arr);
        files_array_reserve(before_arr, BROWSER_SORT_THRESHOLD);

        for(uint32_t i = 0; i < BROWSER_SORT_THRESHOLD; i++) {
            uint32_t v = (i * 97u + 31u) % BROWSER_SORT_THRESHOLD;
            char path[64];
            char cname[64];
            snprintf(path, sizeof(path), "/ext/apps/item_%03u.fap", v);
            snprintf(cname, sizeof(cname), "App_%03u", v);
            ArchiveFile_t item = make_archive_file(
                path,
                cname,
                (v % 5u == 0u) ? ArchiveFileTypeFolder : ArchiveFileTypeApplication,
                0x66,
                false,
                false);
            reset_alloc_counters();
            g_count_allocs = true;
            files_array_push_back(before_arr, item);
            ArchiveFile_t_clear(&item);
            g_count_allocs = false;
            before_load_allocs += g_alloc_count;
        }

        reset_alloc_counters();
        g_count_allocs = true;
        uint64_t t0 = now_ns();
        legacy_quicksort_rec(before_arr->ptr, 0, (int)files_array_size(before_arr) - 1);
        before_sort_ns += now_ns() - t0;
        g_count_allocs = false;
        before_sort_allocs += g_alloc_count;
        files_array_clear(before_arr);

        /* AFTER: push_move, shallow sort */
        files_array_t after_arr;
        files_array_init(after_arr);
        files_array_reserve(after_arr, BROWSER_SORT_THRESHOLD);

        for(uint32_t i = 0; i < BROWSER_SORT_THRESHOLD; i++) {
            uint32_t v = (i * 97u + 31u) % BROWSER_SORT_THRESHOLD;
            char path[64];
            char cname[64];
            snprintf(path, sizeof(path), "/ext/apps/item_%03u.fap", v);
            snprintf(cname, sizeof(cname), "App_%03u", v);
            ArchiveFile_t item = make_archive_file(
                path,
                cname,
                (v % 5u == 0u) ? ArchiveFileTypeFolder : ArchiveFileTypeApplication,
                0x66,
                false,
                false);
            reset_alloc_counters();
            g_count_allocs = true;
            files_array_push_move(after_arr, &item);
            g_count_allocs = false;
            after_load_allocs += g_alloc_count;
        }

        reset_alloc_counters();
        g_count_allocs = true;
        t0 = now_ns();
        files_array_sort(after_arr);
        after_sort_ns += now_ns() - t0;
        g_count_allocs = false;
        after_sort_allocs += g_alloc_count;
        files_array_clear(after_arr);
    }

    assert(after_load_allocs == 0);
    assert(after_sort_allocs == 0);
    printf(
        "BENCH Archive (220 items, %d iters): "
        "push_allocs/dir before=%llu after=%llu | "
        "sort_allocs/dir before=%llu after=%llu | "
        "sort_us/dir before=%.1f after=%.1f\n",
        iters,
        (unsigned long long)(before_load_allocs / (uint64_t)iters),
        (unsigned long long)(after_load_allocs / (uint64_t)iters),
        (unsigned long long)(before_sort_allocs / (uint64_t)iters),
        (unsigned long long)(after_sort_allocs / (uint64_t)iters),
        (double)before_sort_ns / (double)iters / 1000.0,
        (double)after_sort_ns / (double)iters / 1000.0);
}
#endif

int main(int argc, char** argv) {
    test_archive_file_move_swap_hooks();
    test_archive_list_load_sort_and_selected_leak();
    test_archive_sort_zero_allocs();
#ifdef WRAP_ALLOCATORS
    if(argc > 1 && strcmp(argv[1], "--bench") == 0) {
        bench_archive_220_items();
    }
#else
    (void)argc;
    (void)argv;
#endif
    puts("All Archive move/swap host tests passed.");
    return 0;
}
