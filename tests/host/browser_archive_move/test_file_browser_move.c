/* Host tests and benchmark for FileBrowser shallow move/swap hooks,
 * items_array_push_move, and selected FuriString cleanup in file_browser.c. */

#define _POSIX_C_SOURCE 200809L

#include <assert.h>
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

/* Include the real production source so static hooks and callbacks are tested directly. */
#include "applications/services/gui/modules/file_browser.c"

/* --- Stubs for FileBrowser dependencies --- */

struct Icon {
    int dummy;
};

const Icon I_loading_10px = {0};
const Icon I_back_10px = {0};
const Icon I_dir_10px = {0};
const Icon I_unknown_10px = {0};
const Icon A_Loading_24 = {0};

MomentumSettings momentum_settings = {.sort_dirs_first = true};

struct View {
    void* model;
    void* context;
    bool locked;
};

View* view_alloc(void) {
    View* v = calloc(1, sizeof(View));
    assert(v != NULL);
    return v;
}

void view_free(View* view) {
    free(view->model);
    free(view);
}

void view_allocate_model(View* view, ViewModelType type, size_t size) {
    (void)type;
    view->model = calloc(1, size);
    assert(view->model != NULL);
}

void view_set_context(View* view, void* context) {
    view->context = context;
}

void view_set_draw_callback(View* view, ViewDrawCallback callback) {
    (void)view;
    (void)callback;
}

void view_set_input_callback(View* view, ViewInputCallback callback) {
    (void)view;
    (void)callback;
}

void view_set_enter_callback(View* view, ViewCallback callback) {
    (void)view;
    (void)callback;
}

void view_set_exit_callback(View* view, ViewCallback callback) {
    (void)view;
    (void)callback;
}

void* view_get_model(View* view) {
    assert(!view->locked);
    view->locked = true;
    return view->model;
}

void view_commit_model(View* view, bool update) {
    (void)update;
    assert(view->locked);
    view->locked = false;
}

void view_scroll_timer_init(
    ViewScrollTimer* scroll,
    View* view,
    size_t scroll_counter_offset,
    size_t scroll_needed_offset) {
    (void)scroll;
    (void)view;
    (void)scroll_counter_offset;
    (void)scroll_needed_offset;
}

void view_scroll_timer_deinit(ViewScrollTimer* scroll) {
    (void)scroll;
}

void view_scroll_timer_enter(ViewScrollTimer* scroll) {
    (void)scroll;
}

void view_scroll_timer_exit(ViewScrollTimer* scroll) {
    (void)scroll;
}

void view_scroll_timer_arm(ViewScrollTimer* scroll) {
    (void)scroll;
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

void file_browser_worker_free(BrowserWorker* browser) {
    (void)browser;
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

const char* file_browser_worker_get_path_current(BrowserWorker* browser) {
    (void)browser;
    return "/ext";
}

void path_extract_filename(FuriString* path, FuriString* filename, bool trim_ext) {
    const char* cstr = furi_string_get_cstr(path);
    const char* slash = strrchr(cstr, '/');
    const char* base = slash ? slash + 1 : cstr;
    furi_string_set_str(filename, base);
    if(trim_ext) {
        size_t dot = furi_string_search_rchar(filename, '.');
        if(dot != FURI_STRING_FAILURE && dot > 0) {
            furi_string_left(filename, dot);
        }
    }
}

void path_concat(const char* path_a, const char* path_b, FuriString* out_path) {
    furi_string_printf(out_path, "%s/%s", path_a, path_b);
}

/* --- Helpers --- */

static BrowserItem_t make_browser_item(
    const char* name,
    const char* display_name,
    BrowserItemType type,
    uint8_t icon_byte) {
    BrowserItem_t item;
    item.name = furi_string_alloc_set_str(name);
    item.display_name = furi_string_alloc_set_str(display_name);
    item.type = type;
    if(icon_byte != 0) {
        item.custom_icon_data = malloc(CUSTOM_ICON_MAX_SIZE);
        memset(item.custom_icon_data, icon_byte, CUSTOM_ICON_MAX_SIZE);
    } else {
        item.custom_icon_data = NULL;
    }
    return item;
}

static bool
    test_item_load_cb(FuriString* path, void* context, uint8_t** icon, FuriString* item_name) {
    (void)context;
    const char* cstr = furi_string_get_cstr(path);
    /* Give every 3rd file a custom icon and custom display name. */
    size_t len = strlen(cstr);
    if(len >= 5 && (cstr[len - 5] % 3) == 0) {
        memset(*icon, (uint8_t)(0x40 + (cstr[len - 5] & 0x3F)), CUSTOM_ICON_MAX_SIZE);
        const char* slash = strrchr(cstr, '/');
        furi_string_printf(item_name, "Custom_%s", slash ? slash + 1 : cstr);
        return true;
    }
    return false;
}

/* --- Unit Tests --- */

static void test_browser_item_move_swap_hooks(void) {
    /* 1. INIT_MOVE transfers pointers directly and zeroes source pointers */
    BrowserItem_t src = make_browser_item("alpha.sub", "Alpha", BrowserItemTypeFile, 0xA5);
    FuriString* orig_name = src.name;
    FuriString* orig_disp = src.display_name;
    uint8_t* orig_icon = src.custom_icon_data;

    BrowserItem_t dst;
#ifdef WRAP_ALLOCATORS
    reset_alloc_counters();
    g_count_allocs = true;
#endif
    BrowserItem_t_init_move(&dst, &src);
#ifdef WRAP_ALLOCATORS
    g_count_allocs = false;
    assert(g_alloc_count == 0);
    assert(g_free_count == 0);
#endif
    assert(dst.name == orig_name);
    assert(dst.display_name == orig_disp);
    assert(dst.custom_icon_data == orig_icon);
    assert(dst.type == BrowserItemTypeFile);
    assert(src.name == NULL);
    assert(src.display_name == NULL);
    assert(src.custom_icon_data == NULL);

    /* 2. MOVE clears populated destination before taking ownership */
    BrowserItem_t overwrite = make_browser_item("beta.nfc", "Beta", BrowserItemTypeFile, 0x5A);
    FuriString* beta_name = overwrite.name;
    FuriString* beta_disp = overwrite.display_name;
    uint8_t* beta_icon = overwrite.custom_icon_data;

#ifdef WRAP_ALLOCATORS
    reset_alloc_counters();
    g_count_allocs = true;
#endif
    BrowserItem_t_move(&dst, &overwrite);
#ifdef WRAP_ALLOCATORS
    g_count_allocs = false;
    assert(g_alloc_count == 0);
    assert(g_free_count > 0);
#endif
    assert(dst.name == beta_name);
    assert(dst.display_name == beta_disp);
    assert(dst.custom_icon_data == beta_icon);
    assert(dst.custom_icon_data[0] == 0x5A);
    assert(overwrite.name == NULL);
    assert(overwrite.display_name == NULL);
    assert(overwrite.custom_icon_data == NULL);

    /* 3. Self-move is a safe no-op */
#ifdef WRAP_ALLOCATORS
    reset_alloc_counters();
    g_count_allocs = true;
#endif
    BrowserItem_t_move(&dst, &dst);
#ifdef WRAP_ALLOCATORS
    g_count_allocs = false;
    assert(g_alloc_count == 0);
    assert(g_free_count == 0);
#endif
    assert(dst.name == beta_name);
    assert(strcmp(furi_string_get_cstr(dst.name), "beta.nfc") == 0);

    /* 4. SWAP exchanges pointers in place with zero allocations */
    BrowserItem_t other = make_browser_item("dir_a", "dir_a", BrowserItemTypeFolder, 0);
    FuriString* other_name = other.name;
    FuriString* other_disp = other.display_name;

#ifdef WRAP_ALLOCATORS
    reset_alloc_counters();
    g_count_allocs = true;
#endif
    BrowserItem_t_swap(&dst, &other);
#ifdef WRAP_ALLOCATORS
    g_count_allocs = false;
    assert(g_alloc_count == 0);
    assert(g_free_count == 0);
#endif
    assert(dst.name == other_name);
    assert(dst.display_name == other_disp);
    assert(dst.custom_icon_data == NULL);
    assert(dst.type == BrowserItemTypeFolder);
    assert(other.name == beta_name);
    assert(other.display_name == beta_disp);
    assert(other.custom_icon_data == beta_icon);
    assert(other.type == BrowserItemTypeFile);

    /* 5. items_array_push_move and items_array_swap_at perform zero allocations */
    items_array_t arr;
    items_array_init(arr);
    items_array_reserve(arr, 4);

#ifdef WRAP_ALLOCATORS
    reset_alloc_counters();
    g_count_allocs = true;
#endif
    items_array_push_move(arr, &dst);
    items_array_push_move(arr, &other);
    items_array_swap_at(arr, 0, 1);
    items_array_swap_at(arr, 0, 0);
#ifdef WRAP_ALLOCATORS
    g_count_allocs = false;
    assert(g_alloc_count == 0);
    assert(g_free_count == 0);
#endif
    assert(items_array_get(arr, 0)->name == beta_name);
    assert(items_array_get(arr, 1)->name == other_name);

    items_array_clear(arr);
    puts("PASS test_browser_item_move_swap_hooks");
}

static void run_browser_directory_open(bool sort_dirs_first, int repeat_count) {
    momentum_settings.sort_dirs_first = sort_dirs_first;

    FuriString* result_path = furi_string_alloc();
    FileBrowser* browser = file_browser_alloc(result_path);
    file_browser_configure(browser, "*", "/ext", false, false, NULL, false);
    file_browser_set_item_callback(browser, test_item_load_cb, NULL);

    /* Non-root directory: 1 back item + 219 entries = 220 == BROWSER_SORT_THRESHOLD */
    const uint32_t fs_item_cnt = BROWSER_SORT_THRESHOLD - 1;
    const int32_t preselected_fs_idx = 137;

    FuriString* item_path = furi_string_alloc();
    char expected_selected_name[64];

    for(int run = 0; run < repeat_count; run++) {
        browser_folder_open_cb(browser, fs_item_cnt, preselected_fs_idx, false);
        browser_list_load_cb(browser, 0);

        for(uint32_t i = 0; i < fs_item_cnt; i++) {
            /* Deterministic pseudo-random order using coprime stride (gcd(71, 219) == 1) */
            uint32_t v = (i * 71u + (uint32_t)run * 19u + 11u) % fs_item_cnt;
            bool is_folder = (v % 4u) == 0u;
            if(is_folder) {
                furi_string_printf(item_path, "/ext/test/Folder_%03u", v);
            } else {
                furi_string_printf(item_path, "/ext/test/file_%03u.sub", v);
            }
            if((int32_t)i == preselected_fs_idx) {
                const char* slash = strrchr(furi_string_get_cstr(item_path), '/');
                snprintf(expected_selected_name, sizeof(expected_selected_name), "%s", slash + 1);
            }
            browser_list_item_cb(browser, item_path, is_folder, false);
        }

        /* Final callback triggers sort + selected restore + selected free */
        browser_list_item_cb(browser, NULL, false, true);

        FileBrowserModel* model = browser->view->model;
        assert(items_array_size(model->items) == BROWSER_SORT_THRESHOLD);
        assert(items_array_get(model->items, 0)->type == BrowserItemTypeBack);

        /* Verify exact sort order */
        for(size_t i = 1; i + 1 < items_array_size(model->items); i++) {
            const BrowserItem_t* a = items_array_get(model->items, i);
            const BrowserItem_t* b = items_array_get(model->items, i + 1);
            assert(BrowserItem_t_cmp(a, b) <= 0);
        }

        /* Verify selected item index was preserved */
        assert(model->item_idx > 0);
        assert((size_t)model->item_idx < items_array_size(model->items));
        assert(
            strcmp(
                furi_string_get_cstr(items_array_get(model->items, model->item_idx)->name),
                expected_selected_name) == 0);

        /* Verify custom icon integrity */
        size_t custom_icons_seen = 0;
        for(size_t i = 1; i < items_array_size(model->items); i++) {
            const BrowserItem_t* it = items_array_get(model->items, i);
            if(it->custom_icon_data != NULL) {
                const char* n = furi_string_get_cstr(it->name);
                size_t nlen = strlen(n);
                assert(nlen >= 5);
                uint8_t expected_byte = (uint8_t)(0x40 + (n[nlen - 5] & 0x3F));
                assert(it->custom_icon_data[0] == expected_byte);
                assert(it->custom_icon_data[CUSTOM_ICON_MAX_SIZE - 1] == expected_byte);
                custom_icons_seen++;
            }
        }
        assert(custom_icons_seen > 0);
    }

    furi_string_free(item_path);
    file_browser_free(browser);
    furi_string_free(result_path);
}

static void test_browser_list_load_sort_and_selected_leak(void) {
    run_browser_directory_open(true, 5);
    run_browser_directory_open(false, 5);
    puts("PASS test_browser_list_load_sort_and_selected_leak");
}

static void test_browser_sort_zero_allocs(void) {
    momentum_settings.sort_dirs_first = true;
    items_array_t items;
    items_array_init(items);
    items_array_reserve(items, BROWSER_SORT_THRESHOLD);

    BrowserItem_t back;
    BrowserItem_t_init(&back);
    back.type = BrowserItemTypeBack;
    items_array_push_move(items, &back);

    for(uint32_t i = 0; i < BROWSER_SORT_THRESHOLD - 1; i++) {
        uint32_t v = (i * 97u + 31u) % (BROWSER_SORT_THRESHOLD - 1);
        char name[64];
        snprintf(name, sizeof(name), (v % 4u == 0u) ? "Dir_%03u" : "File_%03u.sub", v);
        BrowserItem_t item = make_browser_item(
            name,
            name,
            (v % 4u == 0u) ? BrowserItemTypeFolder : BrowserItemTypeFile,
            (v % 3u == 0u) ? 0x33 : 0);
        items_array_push_move(items, &item);
    }

#ifdef WRAP_ALLOCATORS
    reset_alloc_counters();
    g_count_allocs = true;
#endif
    items_array_sort(items);
#ifdef WRAP_ALLOCATORS
    g_count_allocs = false;
    assert(g_alloc_count == 0);
    assert(g_free_count == 0);
#endif

    assert(items_array_get(items, 0)->type == BrowserItemTypeBack);
    for(size_t i = 1; i + 1 < items_array_size(items); i++) {
        assert(BrowserItem_t_cmp(items_array_get(items, i), items_array_get(items, i + 1)) <= 0);
    }

    items_array_clear(items);
    puts("PASS test_browser_sort_zero_allocs");
}

#ifdef WRAP_ALLOCATORS
static uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

/* Deep-copy swap simulating legacy M_SWAP_DEFAULT behavior without move hooks */
static void legacy_deep_swap(BrowserItem_t* a, BrowserItem_t* b) {
    BrowserItem_t tmp;
    BrowserItem_t_init_set(&tmp, a);
    BrowserItem_t_set(a, b);
    BrowserItem_t_set(b, &tmp);
    BrowserItem_t_clear(&tmp);
}

static void legacy_quicksort_rec(BrowserItem_t* arr, int left, int right) {
    if(left >= right) return;
    int i = left, j = right;
    BrowserItem_t pivot;
    BrowserItem_t_init_set(&pivot, &arr[(left + right) / 2]);
    while(i <= j) {
        while(BrowserItem_t_cmp(&arr[i], &pivot) < 0)
            i++;
        while(BrowserItem_t_cmp(&arr[j], &pivot) > 0)
            j--;
        if(i <= j) {
            if(i != j) legacy_deep_swap(&arr[i], &arr[j]);
            i++;
            j--;
        }
    }
    BrowserItem_t_clear(&pivot);
    if(left < j) legacy_quicksort_rec(arr, left, j);
    if(i < right) legacy_quicksort_rec(arr, i, right);
}

static void bench_browser_220_items(void) {
    const int iters = 50;
    momentum_settings.sort_dirs_first = true;

    uint64_t before_load_allocs = 0, before_sort_allocs = 0;
    uint64_t after_load_allocs = 0, after_sort_allocs = 0;
    uint64_t before_sort_ns = 0, after_sort_ns = 0;

    for(int iter = 0; iter < iters; iter++) {
        /* BEFORE: push_back + clear, deep-copy sort */
        items_array_t before_arr;
        items_array_init(before_arr);
        items_array_reserve(before_arr, BROWSER_SORT_THRESHOLD);

        for(uint32_t i = 0; i < BROWSER_SORT_THRESHOLD; i++) {
            uint32_t v = (i * 97u + 31u) % BROWSER_SORT_THRESHOLD;
            char name[64];
            snprintf(name, sizeof(name), "item_%03u.sub", v);
            BrowserItem_t item = make_browser_item(
                name, name, (v % 4u == 0u) ? BrowserItemTypeFolder : BrowserItemTypeFile, 0x22);
            reset_alloc_counters();
            g_count_allocs = true;
            items_array_push_back(before_arr, item);
            BrowserItem_t_clear(&item);
            g_count_allocs = false;
            before_load_allocs += g_alloc_count;
        }

        reset_alloc_counters();
        g_count_allocs = true;
        uint64_t t0 = now_ns();
        legacy_quicksort_rec(before_arr->ptr, 0, (int)items_array_size(before_arr) - 1);
        before_sort_ns += now_ns() - t0;
        g_count_allocs = false;
        before_sort_allocs += g_alloc_count;
        items_array_clear(before_arr);

        /* AFTER: push_move, shallow sort */
        items_array_t after_arr;
        items_array_init(after_arr);
        items_array_reserve(after_arr, BROWSER_SORT_THRESHOLD);

        for(uint32_t i = 0; i < BROWSER_SORT_THRESHOLD; i++) {
            uint32_t v = (i * 97u + 31u) % BROWSER_SORT_THRESHOLD;
            char name[64];
            snprintf(name, sizeof(name), "item_%03u.sub", v);
            BrowserItem_t item = make_browser_item(
                name, name, (v % 4u == 0u) ? BrowserItemTypeFolder : BrowserItemTypeFile, 0x22);
            reset_alloc_counters();
            g_count_allocs = true;
            items_array_push_move(after_arr, &item);
            g_count_allocs = false;
            after_load_allocs += g_alloc_count;
        }

        reset_alloc_counters();
        g_count_allocs = true;
        t0 = now_ns();
        items_array_sort(after_arr);
        after_sort_ns += now_ns() - t0;
        g_count_allocs = false;
        after_sort_allocs += g_alloc_count;
        items_array_clear(after_arr);
    }

    assert(after_load_allocs == 0);
    assert(after_sort_allocs == 0);
    printf(
        "BENCH FileBrowser (220 items, %d iters): "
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
    test_browser_item_move_swap_hooks();
    test_browser_list_load_sort_and_selected_leak();
    test_browser_sort_zero_allocs();
#ifdef WRAP_ALLOCATORS
    if(argc > 1 && strcmp(argv[1], "--bench") == 0) {
        bench_browser_220_items();
    }
#else
    (void)argc;
    (void)argv;
#endif
    puts("All FileBrowser move/swap host tests passed.");
    return 0;
}
