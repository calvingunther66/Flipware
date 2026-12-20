#include <archive/archive_i.h>
#include <archive/helpers/archive_browser.h>
#include <archive/views/archive_browser_view.h>

#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Function under test from applications/main/archive/scenes/archive_scene_search.c */
extern uint32_t archive_scene_search_dirwalk(void* context);

#define MAX_ITEMS   512
#define MAX_COMMITS 512

typedef struct {
    const char* path;
    bool is_dir;
    DirWalkResult result;
    uint32_t tick_step_ms;
    bool cancel_after;
} MockDirEntry;

typedef struct {
    uint32_t count;
    uint32_t tick;
    bool search_active;
    char row0_path[128];
} CommitRecord;

typedef struct {
    ArchiveFile_t items[MAX_ITEMS];
    size_t item_count;
    CommitRecord commits[MAX_COMMITS];
    size_t commit_count;
} MockBrowser;

struct SceneManager {
    uint32_t search_state;
};

struct Storage {
    int dummy;
};

struct DirWalk {
    const MockDirEntry* entries;
    size_t entry_count;
    size_t index;
    bool open_ok;
    bool opened;
};

static uint32_t g_tick = 0;
static MockBrowser g_browser;
static struct Storage g_storage;
static struct SceneManager g_scene_manager;
static struct DirWalk g_dir_walk_template;
static int g_storage_open_count = 0;

/* --- Furi / Storage / SceneManager / DirWalk / Archive stubs --- */

uint32_t furi_get_tick(void) {
    return g_tick;
}

uint32_t furi_ms_to_ticks(uint32_t milliseconds) {
    return milliseconds;
}

void* furi_record_open(const char* name) {
    assert(strcmp(name, RECORD_STORAGE) == 0);
    g_storage_open_count++;
    return &g_storage;
}

void furi_record_close(const char* name) {
    assert(strcmp(name, RECORD_STORAGE) == 0);
    g_storage_open_count--;
    assert(g_storage_open_count >= 0);
}

FuriThread* furi_thread_alloc_ex(
    const char* name,
    uint32_t stack_size,
    FuriThreadCallback callback,
    void* context) {
    (void)name;
    (void)stack_size;
    (void)callback;
    (void)context;
    return NULL;
}

void furi_thread_start(FuriThread* thread) {
    (void)thread;
}

void view_dispatcher_send_custom_event(ViewDispatcher* view_dispatcher, uint32_t event) {
    (void)view_dispatcher;
    (void)event;
}

void view_dispatcher_switch_to_view(ViewDispatcher* view_dispatcher, uint32_t view_id) {
    (void)view_dispatcher;
    (void)view_id;
}

void text_input_set_header_text(TextInput* text_input, const char* text) {
    (void)text_input;
    (void)text;
}

void text_input_set_result_callback(
    TextInput* text_input,
    TextInputCallback callback,
    void* callback_context,
    char* text_buffer,
    size_t text_buffer_size,
    bool clear_default_text) {
    (void)text_input;
    (void)callback;
    (void)callback_context;
    (void)text_buffer;
    (void)text_buffer_size;
    (void)clear_default_text;
}

void text_input_reset(TextInput* text_input) {
    (void)text_input;
}

uint32_t scene_manager_get_scene_state(const SceneManager* scene_manager, uint32_t scene_id) {
    assert(scene_manager == &g_scene_manager);
    assert(scene_id == ArchiveAppSceneSearch);
    return scene_manager->search_state;
}

void scene_manager_set_scene_state(SceneManager* scene_manager, uint32_t scene_id, uint32_t state) {
    assert(scene_manager == &g_scene_manager);
    assert(scene_id == ArchiveAppSceneSearch);
    scene_manager->search_state = state;
}

bool scene_manager_previous_scene(SceneManager* scene_manager) {
    (void)scene_manager;
    return true;
}

DirWalk* dir_walk_alloc(Storage* storage) {
    assert(storage == &g_storage);
    DirWalk* dw = malloc(sizeof(DirWalk));
    assert(dw != NULL);
    *dw = g_dir_walk_template;
    dw->index = 0;
    dw->opened = false;
    return dw;
}

void dir_walk_free(DirWalk* dir_walk) {
    free(dir_walk);
}

void dir_walk_set_recurse_filter(DirWalk* dir_walk, const char** filter, size_t filter_count) {
    assert(dir_walk != NULL);
    assert(filter != NULL);
    assert(filter_count == 2);
}

bool dir_walk_open(DirWalk* dir_walk, const char* path) {
    assert(dir_walk != NULL);
    assert(strcmp(path, STORAGE_EXT_PATH_PREFIX) == 0);
    dir_walk->opened = dir_walk->open_ok;
    return dir_walk->open_ok;
}

DirWalkResult dir_walk_read(DirWalk* dir_walk, FuriString* return_path, FileInfo* fileinfo) {
    assert(dir_walk != NULL);
    assert(dir_walk->opened);
    if(dir_walk->index >= dir_walk->entry_count) {
        return DirWalkLast;
    }
    const MockDirEntry* e = &dir_walk->entries[dir_walk->index++];
    g_tick += e->tick_step_ms;
    if(e->cancel_after) {
        g_scene_manager.search_state = false;
    }
    if(e->result != DirWalkOK) {
        return e->result;
    }
    furi_string_set(return_path, e->path);
    fileinfo->flags = e->is_dir ? FSF_DIRECTORY : 0;
    fileinfo->size = 0;
    return DirWalkOK;
}

static void mock_browser_reset(void) {
    for(size_t i = 0; i < g_browser.item_count; i++) {
        furi_string_free(g_browser.items[i].path);
    }
    memset(&g_browser, 0, sizeof(g_browser));
}

static void mock_browser_push(const char* path) {
    assert(g_browser.item_count < MAX_ITEMS);
    ArchiveFile_t* item = &g_browser.items[g_browser.item_count++];
    memset(item, 0, sizeof(*item));
    item->path = furi_string_alloc_set(path);
}

void archive_file_array_rm_all(ArchiveBrowserView* browser) {
    (void)browser;
    mock_browser_reset();
}

void archive_add_app_item(ArchiveBrowserView* browser, const char* name) {
    (void)browser;
    mock_browser_push(name);
}

void archive_add_file_item(ArchiveBrowserView* browser, bool is_folder, const char* name) {
    (void)browser;
    assert(!is_folder);
    mock_browser_push(name);
}

ArchiveFile_t* archive_get_file_at(ArchiveBrowserView* browser, size_t pos) {
    (void)browser;
    assert(pos < g_browser.item_count);
    return &g_browser.items[pos];
}

void archive_set_item_count(ArchiveBrowserView* browser, uint32_t count) {
    (void)browser;
    /* Invariant: committed item_cnt must never exceed backing array size */
    assert(count <= g_browser.item_count);
    assert(g_browser.commit_count < MAX_COMMITS);
    CommitRecord* rec = &g_browser.commits[g_browser.commit_count++];
    rec->count = count;
    rec->tick = g_tick;
    rec->search_active = (g_scene_manager.search_state != 0);
    snprintf(
        rec->row0_path,
        sizeof(rec->row0_path),
        "%s",
        g_browser.item_count > 0 ? furi_string_get_cstr(g_browser.items[0].path) : "");
}

static void setup_search(
    ArchiveApp* app,
    const char* query,
    uint32_t start_tick,
    const MockDirEntry* entries,
    size_t entry_count,
    bool open_ok) {
    mock_browser_reset();
    memset(app, 0, sizeof(*app));
    app->scene_manager = &g_scene_manager;
    app->browser = (ArchiveBrowserView*)&g_browser;
    snprintf(app->text_store, sizeof(app->text_store), "%s", query);

    /* Simulate archive_scene_search_on_event setup */
    mock_browser_push("/app:search/Cancel search");
    g_scene_manager.search_state = true;
    g_tick = start_tick;
    g_storage_open_count = 0;

    g_dir_walk_template.entries = entries;
    g_dir_walk_template.entry_count = entry_count;
    g_dir_walk_template.open_ok = open_ok;
}

/* --- Tests --- */

static void test_throttled_populated_walk(void) {
    /* 200 matching .sub files + 20 non-matching + 5 dirs, 10 ms per entry */
    enum {
        MATCH_COUNT = 200,
        TOTAL_ENTRIES = 225
    };
    static char paths[TOTAL_ENTRIES][64];
    static MockDirEntry entries[TOTAL_ENTRIES];

    size_t idx = 0;
    for(size_t i = 0; i < 5; i++) {
        snprintf(paths[idx], sizeof(paths[idx]), "/ext/subghz/dir_%zu", i);
        entries[idx] = (MockDirEntry){
            .path = paths[idx],
            .is_dir = true,
            .result = DirWalkOK,
            .tick_step_ms = 5,
        };
        idx++;
    }
    for(size_t i = 0; i < 20; i++) {
        snprintf(paths[idx], sizeof(paths[idx]), "/ext/nfc/card_%zu.nfc", i);
        entries[idx] = (MockDirEntry){
            .path = paths[idx],
            .is_dir = false,
            .result = DirWalkOK,
            .tick_step_ms = 5,
        };
        idx++;
    }
    for(size_t i = 0; i < MATCH_COUNT; i++) {
        snprintf(paths[idx], sizeof(paths[idx]), "/ext/subghz/signal_%03zu.sub", i);
        entries[idx] = (MockDirEntry){
            .path = paths[idx],
            .is_dir = false,
            .result = DirWalkOK,
            .tick_step_ms = 10,
        };
        idx++;
    }

    ArchiveApp app;
    setup_search(&app, ".sub", 1000, entries, TOTAL_ENTRIES, true);
    archive_scene_search_dirwalk(&app);

    assert(g_storage_open_count == 0);
    assert(g_browser.item_count == 1 + MATCH_COUNT);

    /* First 4 matches fill rows 1..4 (counts 2..5 = MENU_ITEMS) immediately */
    assert(g_browser.commit_count >= 5);
    assert(g_browser.commits[0].count == 2);
    assert(g_browser.commits[1].count == 3);
    assert(g_browser.commits[2].count == 4);
    assert(g_browser.commits[3].count == 5);
    for(size_t i = 0; i < 4; i++) {
        assert(g_browser.commits[i].search_active == true);
        assert(strcmp(g_browser.commits[i].row0_path, "/app:search/Cancel search") == 0);
    }

    /* Throttled intermediate commits must be >= 250 ms apart */
    for(size_t i = 4; i + 1 < g_browser.commit_count; i++) {
        uint32_t dt = g_browser.commits[i].tick - g_browser.commits[i - 1].tick;
        assert(dt >= 250);
        assert(g_browser.commits[i].search_active == true);
    }

    /* Total commits should be dramatically fewer than 200 baseline commits:
     * 4 initial + floor((196*10)/250) = 7 throttled + 1 final = 12 */
    assert(g_browser.commit_count == 12);

    /* Final commit runs after row 0 update and clearing ArchiveAppSceneSearch */
    const CommitRecord* last = &g_browser.commits[g_browser.commit_count - 1];
    assert(last->count == 1 + MATCH_COUNT);
    assert(last->search_active == false);
    assert(strcmp(last->row0_path, "/app:search/Search for files") == 0);

    size_t commits = g_browser.commit_count;
    mock_browser_reset();
    printf(
        "PASS test_throttled_populated_walk (commits: %zu vs %d baseline)\n",
        commits,
        MATCH_COUNT);
}

static void test_zero_matches(void) {
    MockDirEntry entries[] = {
        {.path = "/ext/nfc/card.nfc", .is_dir = false, .result = DirWalkOK, .tick_step_ms = 10},
        {.path = NULL, .is_dir = false, .result = DirWalkLast, .tick_step_ms = 10},
    };

    ArchiveApp app;
    setup_search(&app, "nonexistent", 500, entries, COUNT_OF(entries), true);
    archive_scene_search_dirwalk(&app);

    assert(g_storage_open_count == 0);
    assert(g_browser.item_count == 2);
    assert(
        strcmp(furi_string_get_cstr(g_browser.items[1].path), "/app:search/No results found!") ==
        0);
    assert(g_browser.commit_count == 1);
    assert(g_browser.commits[0].count == 2);
    assert(g_browser.commits[0].search_active == false);
    assert(strcmp(g_browser.commits[0].row0_path, "/app:search/Search for files") == 0);

    mock_browser_reset();
    printf("PASS test_zero_matches\n");
}

static void test_dir_walk_error(void) {
    static char paths[10][64];
    MockDirEntry entries[11];
    for(size_t i = 0; i < 10; i++) {
        snprintf(paths[i], sizeof(paths[i]), "/ext/subghz/a_%zu.sub", i);
        entries[i] = (MockDirEntry){
            .path = paths[i],
            .is_dir = false,
            .result = DirWalkOK,
            .tick_step_ms = 10,
        };
    }
    entries[10] = (MockDirEntry){
        .path = NULL,
        .is_dir = false,
        .result = DirWalkError,
        .tick_step_ms = 10,
    };

    ArchiveApp app;
    setup_search(&app, "a_", 100, entries, COUNT_OF(entries), true);
    archive_scene_search_dirwalk(&app);

    assert(g_storage_open_count == 0);
    assert(g_browser.item_count == 12); /* row 0 + 10 matches + error */
    assert(
        strcmp(
            furi_string_get_cstr(g_browser.items[11].path),
            "/app:search/Error while searching!") == 0);
    /* 4 immediate commits (counts 2..5) + 1 consolidated final commit */
    assert(g_browser.commit_count == 5);
    const CommitRecord* last = &g_browser.commits[g_browser.commit_count - 1];
    assert(last->count == 12);
    assert(last->search_active == false);
    assert(strcmp(last->row0_path, "/app:search/Search for files") == 0);

    mock_browser_reset();
    printf("PASS test_dir_walk_error\n");
}

static void test_dir_walk_open_failure(void) {
    ArchiveApp app;
    setup_search(&app, "a", 100, NULL, 0, false);
    archive_scene_search_dirwalk(&app);

    assert(g_storage_open_count == 0);
    assert(g_browser.item_count == 2);
    assert(
        strcmp(
            furi_string_get_cstr(g_browser.items[1].path), "/app:search/Error while searching!") ==
        0);
    assert(g_browser.commit_count == 1);
    assert(g_browser.commits[0].count == 2);
    assert(g_browser.commits[0].search_active == false);
    assert(strcmp(g_browser.commits[0].row0_path, "/app:search/Search for files") == 0);

    mock_browser_reset();
    printf("PASS test_dir_walk_open_failure\n");
}

static void test_cancel_mid_search(void) {
    static char paths[20][64];
    MockDirEntry entries[20];
    for(size_t i = 0; i < 20; i++) {
        snprintf(paths[i], sizeof(paths[i]), "/ext/subghz/key_%zu.sub", i);
        entries[i] = (MockDirEntry){
            .path = paths[i],
            .is_dir = false,
            .result = DirWalkOK,
            .tick_step_ms = 10,
            .cancel_after = (i == 11), /* cancel after 12th match */
        };
    }

    ArchiveApp app;
    setup_search(&app, "key_", 0, entries, COUNT_OF(entries), true);
    archive_scene_search_dirwalk(&app);

    assert(g_storage_open_count == 0);
    assert(g_browser.item_count == 13); /* row 0 + 12 matches */
    /* 4 initial commits (counts 2..5) + 1 final commit on exit */
    assert(g_browser.commit_count == 5);
    const CommitRecord* last = &g_browser.commits[g_browser.commit_count - 1];
    assert(last->count == 13);
    assert(last->search_active == false);
    assert(strcmp(last->row0_path, "/app:search/Search for files") == 0);

    mock_browser_reset();
    printf("PASS test_cancel_mid_search\n");
}

static void test_tick_wraparound(void) {
    static char paths[30][64];
    MockDirEntry entries[30];
    for(size_t i = 0; i < 30; i++) {
        snprintf(paths[i], sizeof(paths[i]), "/ext/subghz/wrap_%zu.sub", i);
        entries[i] = (MockDirEntry){
            .path = paths[i],
            .is_dir = false,
            .result = DirWalkOK,
            .tick_step_ms = 20,
        };
    }

    ArchiveApp app;
    /* Start 100 ticks before UINT32_MAX so wraparound happens mid-walk */
    setup_search(&app, "wrap_", UINT32_MAX - 100U, entries, COUNT_OF(entries), true);
    archive_scene_search_dirwalk(&app);

    assert(g_storage_open_count == 0);
    assert(g_browser.item_count == 31);
    /* 4 initial (ticks -80, -60, -40, -20) + 2 throttled across wraparound (240, 500 -> +260ms each) + 1 final = 7 */
    assert(g_browser.commit_count == 7);
    for(size_t i = 4; i + 1 < g_browser.commit_count; i++) {
        uint32_t dt = g_browser.commits[i].tick - g_browser.commits[i - 1].tick;
        assert(dt >= 250);
    }
    const CommitRecord* last = &g_browser.commits[g_browser.commit_count - 1];
    assert(last->count == 31);
    assert(last->search_active == false);
    assert(strcmp(last->row0_path, "/app:search/Search for files") == 0);

    mock_browser_reset();
    printf("PASS test_tick_wraparound\n");
}

int main(void) {
    test_throttled_populated_walk();
    test_zero_matches();
    test_dir_walk_error();
    test_dir_walk_open_failure();
    test_cancel_mid_search();
    test_tick_wraparound();
    printf("All archive_search host tests passed.\n");
    return 0;
}
