#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <furi.h>
#include <storage/storage.h>

// Mock storage state with FatFS-like 32-byte aligned offsets (dptr = raw_idx * 32)
typedef struct {
    char name[64];
    bool is_dir;
} MockEntry;

static MockEntry* mock_entries = NULL;
static uint32_t mock_entry_count = 0;
static uint32_t mock_timestamp = 1000;
static uint32_t mock_dir_read_calls = 0;
static uint32_t mock_dir_tell_calls = 0;
static uint32_t mock_dir_seek_calls = 0;
static uint32_t mock_dir_rewind_calls = 0;
static int mock_open_dirs = 0;
static bool mock_fail_next_seek = false;
static uint32_t mock_thread_flags = 0;
static uint32_t mock_cancel_after_reads = 0;
static uint32_t mock_reads_since_arm = 0;
static uint32_t mock_cancel_flag = 0;

struct Storage {
    int dummy;
};
static Storage mock_storage_instance;

struct File {
    bool open;
    uint32_t pos;
    FS_Error error;
};

void* furi_record_open(const char* name) {
    (void)name;
    return &mock_storage_instance;
}

void furi_record_close(const char* name) {
    (void)name;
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
    return (FuriThread*)0x1;
}

void furi_thread_start(FuriThread* thread) {
    (void)thread;
}

bool furi_thread_join(FuriThread* thread) {
    (void)thread;
    mock_thread_flags = 0;
    return true;
}

void furi_thread_free(FuriThread* thread) {
    (void)thread;
}

FuriThreadId furi_thread_get_id(FuriThread* thread) {
    return (FuriThreadId)thread;
}

uint32_t furi_thread_flags_set(FuriThreadId thread_id, uint32_t flags) {
    (void)thread_id;
    mock_thread_flags |= flags;
    return mock_thread_flags;
}

uint32_t furi_thread_flags_get(void) {
    return mock_thread_flags;
}

uint32_t furi_thread_flags_wait(uint32_t flags, uint32_t options, uint32_t timeout) {
    (void)flags;
    (void)options;
    (void)timeout;
    return 0;
}

File* storage_file_alloc(Storage* storage) {
    (void)storage;
    File* f = calloc(1, sizeof(File));
    assert(f != NULL);
    return f;
}

void storage_file_free(File* file) {
    if(file->open) {
        storage_dir_close(file);
    }
    free(file);
}

FS_Error storage_file_get_error(File* file) {
    return file->error;
}

bool storage_dir_open(File* file, const char* path) {
    (void)path;
    assert(!file->open);
    file->open = true;
    file->pos = 0;
    file->error = FSE_OK;
    mock_open_dirs++;
    return true;
}

bool storage_dir_close(File* file) {
    if(file->open) {
        file->open = false;
        mock_open_dirs--;
    }
    file->error = FSE_OK;
    return true;
}

bool storage_dir_read(File* file, FileInfo* fileinfo, char* name, uint16_t name_length) {
    assert(file->open);
    mock_dir_read_calls++;
    if(mock_cancel_after_reads > 0) {
        mock_reads_since_arm++;
        if(mock_reads_since_arm >= mock_cancel_after_reads) {
            mock_thread_flags |= mock_cancel_flag;
            mock_cancel_after_reads = 0;
        }
    }
    if(file->pos >= mock_entry_count) {
        file->error = FSE_NOT_EXIST;
        if(name && name_length > 0) name[0] = '\0';
        return false;
    }
    const MockEntry* e = &mock_entries[file->pos++];
    if(fileinfo) {
        fileinfo->flags = e->is_dir ? FSF_DIRECTORY : 0;
        fileinfo->size = 128;
    }
    if(name && name_length > 0) {
        snprintf(name, name_length, "%s", e->name);
    }
    file->error = FSE_OK;
    return true;
}

bool storage_dir_rewind(File* file) {
    assert(file->open);
    mock_dir_rewind_calls++;
    file->pos = 0;
    file->error = FSE_OK;
    return true;
}

uint32_t storage_dir_tell(File* file) {
    assert(file->open);
    mock_dir_tell_calls++;
    file->error = FSE_OK;
    return file->pos * 32u;
}

bool storage_dir_seek(File* file, uint32_t offset) {
    assert(file->open);
    mock_dir_seek_calls++;
    if(mock_fail_next_seek) {
        mock_fail_next_seek = false;
        file->error = FSE_INTERNAL;
        return false;
    }
    if((offset % 32u) != 0 || (offset / 32u) > mock_entry_count) {
        file->error = FSE_INTERNAL;
        return false;
    }
    file->pos = offset / 32u;
    file->error = FSE_OK;
    return true;
}

FS_Error storage_common_stat(Storage* storage, const char* path, FileInfo* fileinfo) {
    (void)storage;
    (void)path;
    if(fileinfo) {
        fileinfo->flags = FSF_DIRECTORY;
        fileinfo->size = 0;
    }
    return FSE_OK;
}

FS_Error storage_common_timestamp(Storage* storage, const char* path, uint32_t* timestamp) {
    (void)storage;
    (void)path;
    *timestamp = mock_timestamp;
    return FSE_OK;
}

// Include the real BrowserWorker implementation under test
#include "applications/services/gui/modules/file_browser_worker.c"

typedef struct {
    char items[128][96];
    uint32_t count;
    uint32_t load_offset;
    bool got_last;
} CaptureCtx;

static void capture_list_cb(void* ctx, uint32_t offset) {
    CaptureCtx* c = ctx;
    c->count = 0;
    c->load_offset = offset;
    c->got_last = false;
}

static void capture_item_cb(void* ctx, FuriString* item_path, bool is_folder, bool is_last) {
    (void)is_folder;
    CaptureCtx* c = ctx;
    if(is_last) {
        c->got_last = true;
        return;
    }
    assert(c->count < 128);
    snprintf(
        c->items[c->count], sizeof(c->items[c->count]), "%s", furi_string_get_cstr(item_path));
    c->count++;
}

static void setup_mock_folder(uint32_t matching_count, bool include_hidden_and_unmatched) {
    free(mock_entries);
    uint32_t extra = include_hidden_and_unmatched ? (matching_count / 10) : 0;
    mock_entry_count = matching_count + extra;
    mock_entries = calloc(mock_entry_count, sizeof(MockEntry));
    assert(mock_entries != NULL);

    uint32_t m = 0;
    uint32_t idx = 0;
    for(uint32_t i = 0; i < matching_count; i++) {
        if(include_hidden_and_unmatched && (i % 10 == 0) && (idx + 1 < mock_entry_count)) {
            snprintf(mock_entries[idx].name, sizeof(mock_entries[idx].name), ".hidden_%u.sub", i);
            mock_entries[idx].is_dir = false;
            idx++;
        }
        snprintf(mock_entries[idx].name, sizeof(mock_entries[idx].name), "item_%05u.sub", m++);
        mock_entries[idx].is_dir = false;
        idx++;
    }
    mock_entry_count = idx;
}

static void verify_page_matches(
    BrowserWorker* browser,
    FuriString* path,
    uint32_t offset,
    uint32_t page_size,
    uint32_t total_matching) {
    CaptureCtx cap = {0};
    browser->cb_ctx = &cap;
    browser->list_load_cb = capture_list_cb;
    browser->list_item_cb = capture_item_cb;

    uint32_t expected_count = (offset + page_size <= total_matching) ? page_size :
                                                                       (total_matching - offset);
    uint32_t reads_before = mock_dir_read_calls;
    bool ok = browser_folder_load_chunked(browser, path, offset, page_size);
    uint32_t page_reads = mock_dir_read_calls - reads_before;

    assert(mock_open_dirs == 0);
    assert(cap.got_last);
    assert(cap.load_offset == offset);
    assert(cap.count == expected_count);
    assert(ok == (expected_count == page_size));
    assert(page_reads <= browser->checkpoint_stride + page_size);

    for(uint32_t i = 0; i < expected_count; i++) {
        char expected[96];
        snprintf(expected, sizeof(expected), "/ext/subghz/item_%05u.sub", offset + i);
        assert(strcmp(cap.items[i], expected) == 0);
    }
}

static void test_scroll_benchmark(uint32_t n_items, uint32_t max_total_reads) {
    setup_mock_folder(n_items, false);
    mock_dir_read_calls = 0;
    mock_dir_tell_calls = 0;
    mock_dir_seek_calls = 0;
    mock_timestamp++;

    FuriString* path = furi_string_alloc_set("/ext/subghz");
    FuriString* filename = furi_string_alloc();
    BrowserWorker* browser = file_browser_worker_alloc(path, "/ext", ".sub", true, true);

    uint32_t item_cnt = 0;
    int32_t file_idx = -1;
    assert(browser_folder_init(browser, path, filename, &item_cnt, &file_idx));
    assert(item_cnt == n_items);
    assert(mock_open_dirs == 0);

    // Scroll downward from start to end in 50-item windows (reloading every 25 items like FileBrowser/Archive)
    for(uint32_t offset = 0; offset + 50 <= n_items; offset += 25) {
        verify_page_matches(browser, path, offset, 50, n_items);
    }
    uint32_t total_down_reads = mock_dir_read_calls;
    printf(
        "  [PASS] %u-item downward scroll: %u total storage_dir_read calls (limit < %u), %u seeks\n",
        n_items,
        total_down_reads,
        max_total_reads,
        mock_dir_seek_calls);
    assert(total_down_reads < max_total_reads);

    // Scroll upward from end to start
    for(int32_t offset = (int32_t)n_items - 50; offset >= 0; offset -= 25) {
        verify_page_matches(browser, path, (uint32_t)offset, 50, n_items);
    }

    // Wrap-around rollover from index 0 to final page
    uint32_t reads_before = mock_dir_read_calls;
    verify_page_matches(browser, path, n_items - 50, 50, n_items);
    uint32_t rollover_reads = mock_dir_read_calls - reads_before;
    assert(rollover_reads <= browser->checkpoint_stride + 50);

    // Worst-case unaligned offset (stride - 1 past a checkpoint)
    verify_page_matches(browser, path, 249, 50, n_items);

    file_browser_worker_free(browser);
    furi_string_free(filename);
    furi_string_free(path);
}

static void test_memory_and_stride_doubling(void) {
    // 5,000-item folder: checkpoint memory must be < 1 KB (1024 bytes)
    setup_mock_folder(5000, false);
    mock_timestamp++;

    FuriString* path = furi_string_alloc_set("/ext/subghz");
    FuriString* filename = furi_string_alloc();
    BrowserWorker* browser = file_browser_worker_alloc(path, "/ext", ".sub", true, true);

    uint32_t item_cnt = 0;
    int32_t file_idx = -1;
    assert(browser_folder_init(browser, path, filename, &item_cnt, &file_idx));
    assert(item_cnt == 5000);
    size_t mem_5k = (size_t)browser->checkpoints_cap * sizeof(uint32_t);
    printf("  [PASS] 5,000-item folder checkpoint memory: %zu bytes (< 1024 B)\n", mem_5k);
    assert(mem_5k < 1024u);
    verify_page_matches(browser, path, 4950, 50, 5000);

    // 10,500-item folder: stride must double from 25 -> 50 and table stays bounded <= 400 entries
    setup_mock_folder(10500, false);
    mock_timestamp++;
    assert(browser_folder_init(browser, path, filename, &item_cnt, &file_idx));
    assert(item_cnt == 10500);
    assert(browser->checkpoint_stride == 50);
    assert(browser->checkpoints_cap <= BROWSER_CHECKPOINT_MAX_COUNT);
    verify_page_matches(browser, path, 10237, 50, 10500);
    printf(
        "  [PASS] 10,500-item folder compacted to stride=%u, count=%u, cap=%u (%zu bytes)\n",
        browser->checkpoint_stride,
        browser->checkpoints_cnt,
        browser->checkpoints_cap,
        (size_t)browser->checkpoints_cap * sizeof(uint32_t));

    file_browser_worker_free(browser);
    furi_string_free(filename);
    furi_string_free(path);
}

static void test_invalidation_seek_failure_and_cancellation(void) {
    setup_mock_folder(400, true);
    mock_timestamp = 42;

    FuriString* path = furi_string_alloc_set("/ext/subghz");
    FuriString* filename = furi_string_alloc();
    BrowserWorker* browser = file_browser_worker_alloc(path, "/ext", ".sub", true, true);

    uint32_t item_cnt = 0;
    int32_t file_idx = -1;
    assert(browser_folder_init(browser, path, filename, &item_cnt, &file_idx));
    assert(item_cnt == 400);
    assert(browser->checkpoint_valid);
    assert(browser->checkpoints_cnt > 0);

    // 1. Timestamp mismatch clears checkpoints and falls back cleanly to scanning from 0
    mock_timestamp = 43;
    CaptureCtx cap = {0};
    browser->cb_ctx = &cap;
    browser->list_load_cb = capture_list_cb;
    browser->list_item_cb = capture_item_cb;
    assert(browser_folder_load_chunked(browser, path, 200, 50));
    assert(!browser->checkpoint_valid);
    assert(browser->checkpoints_cnt == 0);
    assert(cap.got_last && cap.count == 50);
    assert(strcmp(cap.items[0], "/ext/subghz/item_00200.sub") == 0);
    assert(mock_open_dirs == 0);

    // 2. Re-init, then inject storage_dir_seek failure -> clears checkpoints, rewinds, falls back
    assert(browser_folder_init(browser, path, filename, &item_cnt, &file_idx));
    assert(browser->checkpoint_valid);
    mock_fail_next_seek = true;
    uint32_t rewinds_before = mock_dir_rewind_calls;
    assert(browser_folder_load_chunked(browser, path, 250, 50));
    assert(mock_dir_rewind_calls == rewinds_before + 1);
    assert(!browser->checkpoint_valid);
    assert(browser->checkpoints_cnt == 0);
    assert(cap.got_last && cap.count == 50);
    assert(strcmp(cap.items[0], "/ext/subghz/item_00250.sub") == 0);
    assert(mock_open_dirs == 0);

    // 3. Cancellation during skip loop
    assert(browser_folder_init(browser, path, filename, &item_cnt, &file_idx));
    mock_thread_flags = 0;
    mock_cancel_after_reads = 5;
    mock_reads_since_arm = 0;
    mock_cancel_flag = WorkerEvtFolderExit;
    cap.got_last = false;
    assert(!browser_folder_load_chunked(browser, path, 270, 50));
    assert(!cap.got_last);
    assert(mock_open_dirs == 0);

    // 4. Cancellation during read loop
    mock_thread_flags = 0;
    mock_cancel_after_reads = 10;
    mock_reads_since_arm = 0;
    mock_cancel_flag = WorkerEvtStop;
    cap.got_last = false;
    assert(!browser_folder_load_chunked(browser, path, 250, 50));
    assert(!cap.got_last);
    assert(cap.count < 50);
    assert(mock_open_dirs == 0);
    mock_thread_flags = 0;

    printf(
        "  [PASS] Timestamp invalidation, seek failure fallback, cancellation, and zero idle handles\n");

    file_browser_worker_free(browser);
    furi_string_free(filename);
    furi_string_free(path);
}

int main(void) {
    printf("Testing BrowserWorker sparse checkpoint index...\n");
    test_scroll_benchmark(500, 1500);
    test_scroll_benchmark(1000, 3000);
    test_memory_and_stride_doubling();
    test_invalidation_seek_failure_and_cancellation();
    free(mock_entries);
    printf("BrowserWorker checkpoint tests passed!\n");
    return 0;
}
