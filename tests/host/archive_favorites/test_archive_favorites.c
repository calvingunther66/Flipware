#include <furi.h>
#include <core/memmgr_heap.h>
#include <storage/storage.h>
#include <dialogs/dialogs.h>
#include <momentum/momentum.h>
#include <toolbox/stream/buffered_file_stream.h>
#include <archive/helpers/archive_favorites.h>
#include <archive/helpers/archive_files.h>
#include <archive/helpers/archive_apps.h>
#include <archive/helpers/archive_browser.h>

#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

size_t memmgr_heap_get_max_free_block(void) {
    return 65536;
}

#define MAX_FILES      256
#define MAX_PATH_LEN   256
#define MAX_LIST_ITEMS 256

MomentumSettings momentum_settings = {.sort_dirs_first = false};

typedef struct {
    bool used;
    bool is_dir;
    char path[MAX_PATH_LEN];
    uint8_t* data;
    size_t size;
    size_t cap;
} MemFile;

typedef struct {
    size_t record_open_calls;
    size_t record_close_calls;
    size_t open_calls;
    size_t close_calls;
    size_t read_calls;
    size_t write_calls;
    size_t seek_calls;
    size_t tell_calls;
    size_t size_calls;
    size_t stat_calls;
    size_t exists_calls;
    size_t file_exists_calls;
    size_t remove_calls;
    size_t rename_calls;
} StorageCounters;

struct Storage {
    MemFile files[MAX_FILES];
    StorageCounters counters;
    int open_handles;
    bool fail_open_temp;
    int fail_write_on_call;
    int write_call_seq;
    bool fail_next_read;
    int fail_read_on_call;
    int read_call_seq;
};

struct File {
    Storage* storage;
    MemFile* mem;
    size_t pos;
    bool open;
    FS_Error error;
};

static Storage* g_storage = NULL;

typedef struct {
    char path[MAX_PATH_LEN];
    bool is_dir;
    bool is_app;
} MockItem;

typedef struct {
    MockItem items[MAX_LIST_ITEMS];
    size_t count;
    uint32_t reported_count;
    ArchiveFile_t archive_items[MAX_LIST_ITEMS];
    bool archive_items_inited[MAX_LIST_ITEMS];
    const char* unavailable_app;
} MockBrowser;

static void mock_browser_reset(MockBrowser* b) {
    for(size_t i = 0; i < MAX_LIST_ITEMS; i++) {
        if(b->archive_items_inited[i]) {
            furi_string_free(b->archive_items[i].path);
            furi_string_free(b->archive_items[i].custom_name);
            b->archive_items_inited[i] = false;
        }
    }
    memset(b, 0, sizeof(*b));
}

static void mock_browser_add_save_item(MockBrowser* b, const char* path) {
    assert(b->count < MAX_LIST_ITEMS);
    size_t idx = b->count++;
    b->archive_items[idx].path = furi_string_alloc_set(path);
    b->archive_items[idx].custom_name = furi_string_alloc();
    b->archive_items[idx].custom_icon_data = NULL;
    b->archive_items[idx].type = ArchiveFileTypeUnknown;
    b->archive_items[idx].fav = true;
    b->archive_items[idx].is_app = false;
    b->archive_items_inited[idx] = true;
}

static const char* g_unavailable_app = NULL;

/* Mock archive browser / app / file helpers */

void archive_file_array_rm_all(ArchiveBrowserView* browser) {
    MockBrowser* b = (MockBrowser*)browser;
    for(size_t i = 0; i < MAX_LIST_ITEMS; i++) {
        if(b->archive_items_inited[i]) {
            furi_string_free(b->archive_items[i].path);
            furi_string_free(b->archive_items[i].custom_name);
            b->archive_items_inited[i] = false;
        }
    }
    b->count = 0;
}

void archive_add_app_item(ArchiveBrowserView* browser, const char* name) {
    MockBrowser* b = (MockBrowser*)browser;
    assert(b->count < MAX_LIST_ITEMS);
    size_t idx = b->count;
    MockItem* it = &b->items[idx];
    strncpy(it->path, name, MAX_PATH_LEN - 1);
    it->path[MAX_PATH_LEN - 1] = '\0';
    it->is_dir = false;
    it->is_app = true;
    mock_browser_add_save_item(b, name);
    b->archive_items[idx].is_app = true;
}

void archive_add_file_item(ArchiveBrowserView* browser, bool is_folder, const char* name) {
    MockBrowser* b = (MockBrowser*)browser;
    assert(b->count < MAX_LIST_ITEMS);
    size_t idx = b->count;
    MockItem* it = &b->items[idx];
    strncpy(it->path, name, MAX_PATH_LEN - 1);
    it->path[MAX_PATH_LEN - 1] = '\0';
    it->is_dir = is_folder;
    it->is_app = false;
    mock_browser_add_save_item(b, name);
}

void archive_set_item_count(ArchiveBrowserView* browser, uint32_t count) {
    MockBrowser* b = (MockBrowser*)browser;
    b->reported_count = count;
}

size_t archive_file_get_array_size(ArchiveBrowserView* browser) {
    MockBrowser* b = (MockBrowser*)browser;
    return b->count;
}

ArchiveFile_t* archive_get_file_at(ArchiveBrowserView* browser, size_t idx) {
    MockBrowser* b = (MockBrowser*)browser;
    assert(idx < b->count);
    return &b->archive_items[idx];
}

bool archive_app_is_available(void* context, const char* path) {
    (void)context;
    if(g_unavailable_app && strcmp(path, g_unavailable_app) == 0) {
        return false;
    }
    return strncmp(path, "/app:", 5) == 0;
}

void archive_file_append(const char* path, const char* format, ...) {
    FuriString* string;
    va_list args;
    va_start(args, format);
    string = furi_string_alloc_vprintf(format, args);
    va_end(args);

    Storage* fs_api = furi_record_open(RECORD_STORAGE);
    File* file = storage_file_alloc(fs_api);

    bool res = storage_file_open(file, path, FSAM_WRITE, FSOM_OPEN_APPEND);
    if(res) {
        storage_file_write(file, furi_string_get_cstr(string), furi_string_size(string));
    }

    furi_string_free(string);
    storage_file_close(file);
    storage_file_free(file);
    furi_record_close(RECORD_STORAGE);
}

/* Mock dialogs (unused by core tests, required to link archive_favorites.c) */

struct DialogMessage {
    int dummy;
};

DialogMessage* dialog_message_alloc(void) {
    return calloc(1, sizeof(DialogMessage));
}
void dialog_message_free(DialogMessage* message) {
    free(message);
}
void dialog_message_set_header(
    DialogMessage* m,
    const char* t,
    uint8_t x,
    uint8_t y,
    Align h,
    Align v) {
    (void)m;
    (void)t;
    (void)x;
    (void)y;
    (void)h;
    (void)v;
}
void dialog_message_set_text(
    DialogMessage* m,
    const char* t,
    uint8_t x,
    uint8_t y,
    Align h,
    Align v) {
    (void)m;
    (void)t;
    (void)x;
    (void)y;
    (void)h;
    (void)v;
}
void dialog_message_set_buttons(DialogMessage* m, const char* l, const char* c, const char* r) {
    (void)m;
    (void)l;
    (void)c;
    (void)r;
}
DialogMessageButton dialog_message_show(DialogsApp* app, const DialogMessage* message) {
    (void)app;
    (void)message;
    return DialogMessageButtonBack;
}

/* Mock Storage implementation */

static Storage* mock_storage_alloc(void) {
    return calloc(1, sizeof(Storage));
}

static void mock_storage_free(Storage* storage) {
    for(size_t i = 0; i < MAX_FILES; i++) {
        free(storage->files[i].data);
    }
    free(storage);
}

static void mock_storage_reset_counters(Storage* storage) {
    memset(&storage->counters, 0, sizeof(storage->counters));
    storage->fail_open_temp = false;
    storage->fail_write_on_call = 0;
    storage->write_call_seq = 0;
    storage->fail_next_read = false;
    storage->fail_read_on_call = 0;
    storage->read_call_seq = 0;
}

static MemFile* mock_storage_find(Storage* storage, const char* path) {
    for(size_t i = 0; i < MAX_FILES; i++) {
        if(storage->files[i].used && strcmp(storage->files[i].path, path) == 0) {
            return &storage->files[i];
        }
    }
    return NULL;
}

static MemFile* mock_storage_create(Storage* storage, const char* path, bool is_dir) {
    for(size_t i = 0; i < MAX_FILES; i++) {
        if(!storage->files[i].used) {
            storage->files[i].used = true;
            storage->files[i].is_dir = is_dir;
            strncpy(storage->files[i].path, path, MAX_PATH_LEN - 1);
            storage->files[i].path[MAX_PATH_LEN - 1] = '\0';
            storage->files[i].data = NULL;
            storage->files[i].size = 0;
            storage->files[i].cap = 0;
            return &storage->files[i];
        }
    }
    return NULL;
}

static void mock_storage_seed_file(Storage* storage, const char* path, const char* content) {
    MemFile* f = mock_storage_find(storage, path);
    if(!f) f = mock_storage_create(storage, path, false);
    assert(f != NULL);
    f->is_dir = false;
    size_t len = strlen(content);
    free(f->data);
    f->data = len ? malloc(len) : NULL;
    if(len) memcpy(f->data, content, len);
    f->size = len;
    f->cap = len;
}

static void mock_storage_seed_dir(Storage* storage, const char* path) {
    MemFile* f = mock_storage_find(storage, path);
    if(!f) f = mock_storage_create(storage, path, true);
    assert(f != NULL);
    f->is_dir = true;
}

static char* mock_storage_read_all(Storage* storage, const char* path) {
    MemFile* f = mock_storage_find(storage, path);
    if(!f) return NULL;
    char* out = malloc(f->size + 1);
    if(f->size) memcpy(out, f->data, f->size);
    out[f->size] = '\0';
    return out;
}

void* furi_record_open(const char* name) {
    if(strcmp(name, RECORD_STORAGE) == 0) {
        g_storage->counters.record_open_calls++;
        return g_storage;
    }
    return NULL;
}

void furi_record_close(const char* name) {
    if(strcmp(name, RECORD_STORAGE) == 0) {
        g_storage->counters.record_close_calls++;
    }
}

File* storage_file_alloc(Storage* storage) {
    File* file = calloc(1, sizeof(File));
    file->storage = storage;
    return file;
}

void storage_file_free(File* file) {
    assert(!file->open);
    free(file);
}

bool storage_file_open(
    File* file,
    const char* path,
    FS_AccessMode access_mode,
    FS_OpenMode open_mode) {
    (void)access_mode;
    file->storage->counters.open_calls++;

    if(file->storage->fail_open_temp && strcmp(path, ARCHIVE_FAV_TEMP_PATH) == 0) {
        file->error = FSE_DENIED;
        file->open = false;
        return false;
    }

    MemFile* f = mock_storage_find(file->storage, path);
    if(open_mode == FSOM_OPEN_EXISTING) {
        if(!f || f->is_dir) {
            file->error = FSE_NOT_EXIST;
            return false;
        }
        file->pos = 0;
    } else if(open_mode == FSOM_CREATE_ALWAYS) {
        if(!f) f = mock_storage_create(file->storage, path, false);
        assert(f != NULL);
        f->size = 0;
        file->pos = 0;
    } else if(open_mode == FSOM_OPEN_APPEND) {
        if(!f) f = mock_storage_create(file->storage, path, false);
        assert(f != NULL);
        file->pos = f->size;
    } else if(open_mode == FSOM_CREATE_NEW) {
        if(f) {
            file->error = FSE_EXIST;
            return false;
        }
        f = mock_storage_create(file->storage, path, false);
        assert(f != NULL);
        file->pos = 0;
    } else {
        if(!f) f = mock_storage_create(file->storage, path, false);
        assert(f != NULL);
        file->pos = 0;
    }

    file->mem = f;
    file->open = true;
    file->error = FSE_OK;
    file->storage->open_handles++;
    return true;
}

bool storage_file_close(File* file) {
    file->storage->counters.close_calls++;
    if(file->open) {
        file->storage->open_handles--;
    }
    file->open = false;
    file->mem = NULL;
    file->pos = 0;
    return true;
}

FS_Error storage_file_get_error(File* file) {
    return file->error;
}

bool storage_file_eof(File* file) {
    if(!file->open || !file->mem) return true;
    return file->pos >= file->mem->size;
}

bool storage_file_seek(File* file, uint32_t offset, bool from_start) {
    file->storage->counters.seek_calls++;
    if(!file->open || !file->mem) return false;
    size_t target = from_start ? offset : (file->pos + offset);
    if(target > file->mem->size) target = file->mem->size;
    file->pos = target;
    return true;
}

uint64_t storage_file_tell(File* file) {
    file->storage->counters.tell_calls++;
    if(!file->open || !file->mem) return 0;
    return file->pos;
}

uint64_t storage_file_size(File* file) {
    file->storage->counters.size_calls++;
    if(!file->open || !file->mem) return 0;
    return file->mem->size;
}

bool storage_file_truncate(File* file) {
    if(!file->open || !file->mem) return false;
    file->mem->size = file->pos;
    return true;
}

size_t storage_file_read(File* file, void* buff, size_t bytes_to_read) {
    file->storage->counters.read_calls++;
    file->storage->read_call_seq++;
    if(!file->open || !file->mem) return 0;
    if(file->storage->fail_next_read ||
       (file->storage->fail_read_on_call > 0 &&
        file->storage->read_call_seq == file->storage->fail_read_on_call)) {
        file->storage->fail_next_read = false;
        file->error = FSE_INTERNAL;
        return 0;
    }
    size_t avail = (file->pos < file->mem->size) ? (file->mem->size - file->pos) : 0;
    size_t n = bytes_to_read < avail ? bytes_to_read : avail;
    if(n > 0) {
        memcpy(buff, file->mem->data + file->pos, n);
        file->pos += n;
    }
    return n;
}

size_t storage_file_write(File* file, const void* buff, size_t bytes_to_write) {
    file->storage->counters.write_calls++;
    file->storage->write_call_seq++;
    if(!file->open || !file->mem) return 0;
    if(file->storage->fail_write_on_call > 0 &&
       file->storage->write_call_seq == file->storage->fail_write_on_call) {
        file->error = FSE_INTERNAL;
        return 0;
    }
    size_t needed = file->pos + bytes_to_write;
    if(needed > file->mem->cap) {
        size_t new_cap = file->mem->cap ? file->mem->cap * 2 : 256;
        while(new_cap < needed)
            new_cap *= 2;
        file->mem->data = realloc(file->mem->data, new_cap);
        file->mem->cap = new_cap;
    }
    if(bytes_to_write > 0) {
        memcpy(file->mem->data + file->pos, buff, bytes_to_write);
        file->pos += bytes_to_write;
        if(file->pos > file->mem->size) file->mem->size = file->pos;
    }
    return bytes_to_write;
}

bool storage_file_exists(Storage* storage, const char* path) {
    storage->counters.file_exists_calls++;
    MemFile* f = mock_storage_find(storage, path);
    return f != NULL && !f->is_dir;
}

FS_Error storage_common_stat(Storage* storage, const char* path, FileInfo* fileinfo) {
    storage->counters.stat_calls++;
    MemFile* f = mock_storage_find(storage, path);
    if(!f) return FSE_NOT_EXIST;
    if(fileinfo) {
        fileinfo->flags = f->is_dir ? FSF_DIRECTORY : 0;
        fileinfo->size = f->size;
    }
    return FSE_OK;
}

bool storage_common_exists(Storage* storage, const char* path) {
    storage->counters.exists_calls++;
    FileInfo fi;
    return storage_common_stat(storage, path, &fi) == FSE_OK;
}

FS_Error storage_common_remove(Storage* storage, const char* path) {
    /* Assert no file handles remain open when removing favorites or temp */
    assert(storage->open_handles == 0);
    storage->counters.remove_calls++;
    MemFile* f = mock_storage_find(storage, path);
    if(!f) return FSE_NOT_EXIST;
    free(f->data);
    memset(f, 0, sizeof(*f));
    return FSE_OK;
}

FS_Error storage_common_rename(Storage* storage, const char* old_path, const char* new_path) {
    assert(storage->open_handles == 0);
    storage->counters.rename_calls++;
    MemFile* f = mock_storage_find(storage, old_path);
    if(!f) return FSE_NOT_EXIST;
    storage_common_remove(storage, new_path);
    strncpy(f->path, new_path, MAX_PATH_LEN - 1);
    f->path[MAX_PATH_LEN - 1] = '\0';
    return FSE_OK;
}

bool storage_get_next_filename(
    Storage* storage,
    const char* dirname,
    const char* filename,
    const char* fileextension,
    void* nextfilename,
    uint8_t max_len) {
    (void)storage;
    (void)dirname;
    (void)filename;
    (void)fileextension;
    (void)nextfilename;
    (void)max_len;
    return false;
}

/* ---------------- Unit Tests ---------------- */

static void test_count_and_is_favorite(void) {
    MockBrowser browser = {0};
    g_storage = mock_storage_alloc();

    /* Missing favorites.txt */
    assert(archive_favorites_count(&browser) == 0);
    assert(!archive_is_favorite("/ext/subghz/a.sub"));
    assert(g_storage->open_handles == 0);

    /* Empty favorites.txt */
    mock_storage_seed_file(g_storage, ARCHIVE_FAV_PATH, "");
    assert(archive_favorites_count(&browser) == 0);
    assert(!archive_is_favorite("/ext/subghz/a.sub"));

    /* Blank lines, CRLF, single and multi entries, missing trailing newline */
    mock_storage_seed_file(
        g_storage, ARCHIVE_FAV_PATH, "\n/ext/subghz/a.sub\r\n\n/ext/nfc/b.nfc\n/app:u2f");
    assert(archive_favorites_count(&browser) == 3);
    assert(archive_is_favorite("/ext/subghz/a.sub"));
    assert(archive_is_favorite("/ext/nfc/%s", "b.nfc"));
    assert(archive_is_favorite("/app:u2f"));
    assert(!archive_is_favorite("/ext/nfc/missing.nfc"));
    assert(g_storage->open_handles == 0);

    mock_storage_free(g_storage);
    g_storage = NULL;
    printf("PASS test_count_and_is_favorite\n");
}

static void test_read_single_stat_and_rescan(void) {
    MockBrowser browser = {0};
    g_storage = mock_storage_alloc();
    g_unavailable_app = "/app:setting/removed";

    /* Missing favorites.txt: returns false and must not create favorites.txt */
    assert(!archive_favorites_read(&browser));
    assert(browser.count == 0);
    assert(browser.reported_count == 0);
    assert(mock_storage_find(g_storage, ARCHIVE_FAV_PATH) == NULL);
    assert(mock_storage_find(g_storage, ARCHIVE_FAV_TEMP_PATH) == NULL);

    /* Populate files, dirs, apps, and missing entries */
    mock_storage_seed_file(g_storage, "/ext/subghz/one.sub", "data");
    mock_storage_seed_dir(g_storage, "/ext/nfc");
    mock_storage_seed_file(g_storage, "/ext/apps/Tools/demo.fap", "elf");
    mock_storage_seed_file(
        g_storage,
        ARCHIVE_FAV_PATH,
        "/ext/subghz/one.sub\n"
        "\n"
        "/ext/nfc\n"
        "/ext/subghz/deleted.sub\n"
        "/ext/apps/Tools/demo.fap\n"
        "/app:u2f\n"
        "/app:setting/removed\n");

    mock_storage_reset_counters(g_storage);
    assert(archive_favorites_read(&browser));
    assert(browser.count == 4);
    assert(browser.reported_count == 4);
    assert(strcmp(browser.items[0].path, "/ext/subghz/one.sub") == 0);
    assert(!browser.items[0].is_dir && !browser.items[0].is_app);
    assert(strcmp(browser.items[1].path, "/ext/nfc") == 0);
    assert(browser.items[1].is_dir && !browser.items[1].is_app);
    assert(strcmp(browser.items[2].path, "/ext/apps/Tools/demo.fap") == 0);
    assert(!browser.items[2].is_dir && !browser.items[2].is_app);
    assert(strcmp(browser.items[3].path, "/app:u2f") == 0);
    assert(browser.items[3].is_app);

    /* Single-pass read + prune: 1 read open + 1 temp write open, N stats, 0 file_exists/exists */
    assert(g_storage->counters.open_calls == 2);
    assert(g_storage->counters.close_calls == 2);
    assert(g_storage->counters.exists_calls == 0);
    assert(g_storage->counters.file_exists_calls == 0);
    assert(g_storage->counters.stat_calls == 4);
    /* O(1) SD seek/tell IPCs during read + save (not per-line) */
    assert(g_storage->counters.seek_calls <= 4);
    assert(g_storage->counters.tell_calls <= 4);
    /* Pruning saves valid entries (files, dirs, .fap, available apps) without missing entries */
    char* after = mock_storage_read_all(g_storage, ARCHIVE_FAV_PATH);
    assert(after != NULL);
    assert(
        strcmp(after, "/ext/subghz/one.sub\n/ext/nfc\n/ext/apps/Tools/demo.fap\n/app:u2f\n") == 0);
    free(after);
    assert(mock_storage_find(g_storage, ARCHIVE_FAV_TEMP_PATH) == NULL);
    assert(g_storage->open_handles == 0);

    g_unavailable_app = NULL;
    mock_browser_reset(&browser);
    mock_storage_free(g_storage);
    g_storage = NULL;
    printf("PASS test_read_single_stat_and_rescan\n");
}

static void test_delete_rename_save(void) {
    MockBrowser browser = {0};
    g_storage = mock_storage_alloc();

    /* Delete on missing file returns false and leaves no temp file */
    assert(!archive_favorites_delete("/ext/a.sub"));
    assert(mock_storage_find(g_storage, ARCHIVE_FAV_TEMP_PATH) == NULL);

    /* Rename on missing file returns false */
    assert(!archive_favorites_rename("/ext/a.sub", "/ext/b.sub"));
    assert(mock_storage_find(g_storage, ARCHIVE_FAV_TEMP_PATH) == NULL);

    /* Multi-entry delete */
    mock_storage_seed_file(g_storage, ARCHIVE_FAV_PATH, "/ext/a.sub\n/ext/b.sub\n/ext/c.sub\n");
    assert(archive_favorites_delete("/ext/%s", "b.sub"));
    char* content = mock_storage_read_all(g_storage, ARCHIVE_FAV_PATH);
    assert(strcmp(content, "/ext/a.sub\n/ext/c.sub\n") == 0);
    free(content);

    /* Rename matching entry */
    assert(archive_favorites_rename("/ext/a.sub", "/ext/a_renamed.sub"));
    content = mock_storage_read_all(g_storage, ARCHIVE_FAV_PATH);
    assert(strcmp(content, "/ext/a_renamed.sub\n/ext/c.sub\n") == 0);
    free(content);

    /* Delete remaining entries down to empty */
    assert(archive_favorites_delete("/ext/a_renamed.sub"));
    assert(archive_favorites_delete("/ext/c.sub"));
    content = mock_storage_read_all(g_storage, ARCHIVE_FAV_PATH);
    assert(content != NULL && strcmp(content, "") == 0);
    free(content);
    assert(archive_favorites_count(&browser) == 0);
    assert(archive_favorites_read(&browser));
    assert(browser.count == 0);

    /* Save multi-entry */
    mock_browser_reset(&browser);
    mock_browser_add_save_item(&browser, "/ext/one.sub");
    mock_browser_add_save_item(&browser, "/ext/two.nfc");
    archive_favorites_save(&browser);
    content = mock_storage_read_all(g_storage, ARCHIVE_FAV_PATH);
    assert(strcmp(content, "/ext/one.sub\n/ext/two.nfc\n") == 0);
    free(content);

    /* Save empty list -> clean 0-byte file */
    mock_browser_reset(&browser);
    archive_favorites_save(&browser);
    content = mock_storage_read_all(g_storage, ARCHIVE_FAV_PATH);
    assert(content != NULL && strcmp(content, "") == 0);
    free(content);
    assert(archive_favorites_count(&browser) == 0);
    assert(g_storage->open_handles == 0);

    mock_browser_reset(&browser);
    mock_storage_free(g_storage);
    g_storage = NULL;
    printf("PASS test_delete_rename_save\n");
}

static void test_failure_safety(void) {
    MockBrowser browser = {0};
    g_storage = mock_storage_alloc();
    const char* original = "/ext/keep1.sub\n/ext/keep2.sub\n";

    /* 1. Temp file open failure preserves favorites.txt on delete, rename, and save */
    mock_storage_seed_file(g_storage, ARCHIVE_FAV_PATH, original);
    mock_storage_reset_counters(g_storage);
    g_storage->fail_open_temp = true;
    assert(!archive_favorites_delete("/ext/keep1.sub"));
    char* content = mock_storage_read_all(g_storage, ARCHIVE_FAV_PATH);
    assert(strcmp(content, original) == 0);
    free(content);
    assert(mock_storage_find(g_storage, ARCHIVE_FAV_TEMP_PATH) == NULL);

    mock_storage_reset_counters(g_storage);
    g_storage->fail_open_temp = true;
    assert(!archive_favorites_rename("/ext/keep1.sub", "/ext/new.sub"));
    content = mock_storage_read_all(g_storage, ARCHIVE_FAV_PATH);
    assert(strcmp(content, original) == 0);
    free(content);

    mock_browser_add_save_item(&browser, "/ext/other.sub");
    mock_storage_reset_counters(g_storage);
    g_storage->fail_open_temp = true;
    archive_favorites_save(&browser);
    content = mock_storage_read_all(g_storage, ARCHIVE_FAV_PATH);
    assert(strcmp(content, original) == 0);
    free(content);

    /* 2. Flush/close write failure preserves favorites.txt and cleans up favorites.tmp */
    mock_storage_reset_counters(g_storage);
    g_storage->fail_write_on_call = 1;
    assert(!archive_favorites_delete("/ext/keep1.sub"));
    content = mock_storage_read_all(g_storage, ARCHIVE_FAV_PATH);
    assert(strcmp(content, original) == 0);
    free(content);
    assert(mock_storage_find(g_storage, ARCHIVE_FAV_TEMP_PATH) == NULL);

    mock_storage_reset_counters(g_storage);
    g_storage->fail_write_on_call = 1;
    archive_favorites_save(&browser);
    content = mock_storage_read_all(g_storage, ARCHIVE_FAV_PATH);
    assert(strcmp(content, original) == 0);
    free(content);
    assert(mock_storage_find(g_storage, ARCHIVE_FAV_TEMP_PATH) == NULL);
    assert(g_storage->open_handles == 0);

    /* 3. Mid-read I/O error during archive_favorites_read with stale entry must not truncate */
    FuriString* big_favs = furi_string_alloc();
    furi_string_cat_str(big_favs, "/ext/subghz/stale_entry.sub\n");
    for(size_t i = 0; i < 60; i++) {
        char path[64];
        snprintf(path, sizeof(path), "/ext/subghz/keep_item_%03zu.sub", i);
        mock_storage_seed_file(g_storage, path, "x");
        furi_string_cat_printf(big_favs, "%s\n", path);
    }
    mock_storage_seed_file(g_storage, ARCHIVE_FAV_PATH, furi_string_get_cstr(big_favs));
    mock_storage_reset_counters(g_storage);
    g_storage->fail_read_on_call = 2; /* Fail on second 1024-byte chunk read */
    assert(archive_favorites_read(&browser));
    /* Must NOT have written/replaced favorites.txt (only 1 open for the read) */
    assert(g_storage->counters.open_calls == 1);
    assert(g_storage->counters.rename_calls == 0);
    content = mock_storage_read_all(g_storage, ARCHIVE_FAV_PATH);
    assert(content != NULL && strcmp(content, furi_string_get_cstr(big_favs)) == 0);
    free(content);
    assert(mock_storage_find(g_storage, ARCHIVE_FAV_TEMP_PATH) == NULL);
    assert(g_storage->open_handles == 0);
    furi_string_free(big_favs);

    /* 4. All-stale favorites.txt prunes to empty in 1 read + 1 write */
    mock_storage_seed_file(
        g_storage, ARCHIVE_FAV_PATH, "/ext/subghz/gone1.sub\n/ext/nfc/gone2.nfc\n");
    mock_storage_reset_counters(g_storage);
    assert(archive_favorites_read(&browser));
    assert(browser.count == 0);
    assert(browser.reported_count == 0);
    assert(g_storage->counters.open_calls == 2);
    assert(g_storage->counters.stat_calls == 2);
    assert(g_storage->counters.file_exists_calls == 0);
    content = mock_storage_read_all(g_storage, ARCHIVE_FAV_PATH);
    assert(content != NULL && strcmp(content, "") == 0);
    free(content);
    assert(g_storage->open_handles == 0);

    mock_browser_reset(&browser);
    mock_storage_free(g_storage);
    g_storage = NULL;
    printf("PASS test_failure_safety\n");
}

/* Baseline legacy helpers for before/after IPC comparison */
static bool legacy_read_line(File* file, FuriString* str_result) {
    furi_string_reset(str_result);
    uint8_t buffer[32];
    bool result = false;
    do {
        size_t read_count = storage_file_read(file, buffer, 32);
        if(storage_file_get_error(file) != FSE_OK) return false;
        for(size_t i = 0; i < read_count; i++) {
            if(buffer[i] == '\n') {
                uint32_t position = storage_file_tell(file);
                position = position - read_count + i + 1;
                storage_file_seek(file, position, true);
                result = true;
                break;
            } else {
                furi_string_push_back(str_result, buffer[i]);
            }
        }
        if(result || read_count == 0) break;
    } while(true);
    return result;
}

static void legacy_delete(const char* target) {
    Storage* fs_api = furi_record_open(RECORD_STORAGE);
    File* file = storage_file_alloc(fs_api);
    FuriString* buffer = furi_string_alloc();
    if(storage_file_open(file, ARCHIVE_FAV_PATH, FSAM_READ, FSOM_OPEN_EXISTING)) {
        while(legacy_read_line(file, buffer)) {
            if(!furi_string_size(buffer)) continue;
            if(strcmp(furi_string_get_cstr(buffer), target) != 0) {
                archive_file_append(ARCHIVE_FAV_TEMP_PATH, "%s\n", furi_string_get_cstr(buffer));
            }
        }
    }
    furi_string_free(buffer);
    storage_file_close(file);
    storage_common_remove(fs_api, ARCHIVE_FAV_PATH);
    storage_common_rename(fs_api, ARCHIVE_FAV_TEMP_PATH, ARCHIVE_FAV_PATH);
    storage_common_remove(fs_api, ARCHIVE_FAV_TEMP_PATH);
    storage_file_free(file);
    furi_record_close(RECORD_STORAGE);
}

static void test_ipc_benchmark_100_entries(void) {
    const size_t N = 100;
    MockBrowser browser = {0};
    g_storage = mock_storage_alloc();

    FuriString* favs = furi_string_alloc();
    for(size_t i = 0; i < N; i++) {
        char path[64];
        snprintf(path, sizeof(path), "/ext/subghz/fav_%03zu.sub", i);
        mock_storage_seed_file(g_storage, path, "x");
        furi_string_cat_printf(favs, "%s\n", path);
        mock_browser_add_save_item(&browser, path);
    }

    /* 1. Compare delete IPC counts: legacy vs buffered */
    mock_storage_seed_file(g_storage, ARCHIVE_FAV_PATH, furi_string_get_cstr(favs));
    mock_storage_reset_counters(g_storage);
    legacy_delete("/ext/subghz/fav_050.sub");
    StorageCounters legacy_del = g_storage->counters;

    mock_storage_seed_file(g_storage, ARCHIVE_FAV_PATH, furi_string_get_cstr(favs));
    mock_storage_reset_counters(g_storage);
    assert(archive_favorites_delete("/ext/subghz/fav_050.sub"));
    StorageCounters new_del = g_storage->counters;

    printf(
        "Delete (%zu entries): legacy=(open=%zu close=%zu read=%zu write=%zu seek=%zu tell=%zu), "
        "buffered=(open=%zu close=%zu read=%zu write=%zu seek=%zu tell=%zu)\n",
        N,
        legacy_del.open_calls,
        legacy_del.close_calls,
        legacy_del.read_calls,
        legacy_del.write_calls,
        legacy_del.seek_calls,
        legacy_del.tell_calls,
        new_del.open_calls,
        new_del.close_calls,
        new_del.read_calls,
        new_del.write_calls,
        new_del.seek_calls,
        new_del.tell_calls);

    /* O(1) open/close cycles (2 opens: source + temp, 2 closes) vs O(N) (100 opens/closes) */
    assert(legacy_del.open_calls == N);
    assert(new_del.open_calls == 2);
    assert(new_del.close_calls == 2);
    assert(new_del.seek_calls <= 2);
    assert(new_del.tell_calls <= 2);
    assert(new_del.read_calls < legacy_del.read_calls / 10);
    assert(new_del.write_calls < legacy_del.write_calls / 10);

    /* 2. Save 100 entries: 1 open, 1 close, O(bytes/1024) writes */
    mock_storage_reset_counters(g_storage);
    archive_favorites_save(&browser);
    StorageCounters save_c = g_storage->counters;
    printf(
        "Save (%zu entries): open=%zu close=%zu write=%zu\n",
        N,
        save_c.open_calls,
        save_c.close_calls,
        save_c.write_calls);
    assert(save_c.open_calls == 1);
    assert(save_c.close_calls == 1);
    assert(save_c.write_calls <= 4);

    /* 3. Read 100 entries: 1 open, 1 close, 0 seeks/tells, 100 stats (0 exists) */
    mock_storage_reset_counters(g_storage);
    assert(archive_favorites_read(&browser));
    StorageCounters read_c = g_storage->counters;
    printf(
        "Read (%zu entries): open=%zu close=%zu read=%zu seek=%zu tell=%zu stat=%zu exists=%zu\n",
        N,
        read_c.open_calls,
        read_c.close_calls,
        read_c.read_calls,
        read_c.seek_calls,
        read_c.tell_calls,
        read_c.stat_calls,
        read_c.exists_calls);
    assert(browser.count == N);
    assert(read_c.open_calls == 1);
    assert(read_c.close_calls == 1);
    assert(read_c.seek_calls <= 2);
    assert(read_c.tell_calls <= 2);
    assert(read_c.stat_calls == N);
    assert(read_c.exists_calls == 0);
    assert(read_c.file_exists_calls == 0);

    /* 4. Read + prune 100 entries (90 valid + 10 stale): 1 read open + 1 write open, N stats, 0 file_exists */
    FuriString* mixed_favs = furi_string_alloc();
    for(size_t i = 0; i < N; i++) {
        char path[64];
        if(i % 10 == 0) {
            snprintf(path, sizeof(path), "/ext/subghz/missing_%03zu.sub", i);
        } else {
            snprintf(path, sizeof(path), "/ext/subghz/fav_%03zu.sub", i);
        }
        furi_string_cat_printf(mixed_favs, "%s\n", path);
    }
    mock_storage_seed_file(g_storage, ARCHIVE_FAV_PATH, furi_string_get_cstr(mixed_favs));
    mock_storage_reset_counters(g_storage);
    assert(archive_favorites_read(&browser));
    StorageCounters prune_c = g_storage->counters;
    printf(
        "Read+Prune (%zu entries, 10 stale): open=%zu close=%zu read=%zu write=%zu stat=%zu file_exists=%zu\n",
        N,
        prune_c.open_calls,
        prune_c.close_calls,
        prune_c.read_calls,
        prune_c.write_calls,
        prune_c.stat_calls,
        prune_c.file_exists_calls);
    assert(browser.count == 90);
    assert(prune_c.open_calls == 2); /* 1 read favorites.txt + 1 write favorites.tmp */
    assert(prune_c.close_calls == 2);
    assert(prune_c.stat_calls == N);
    assert(prune_c.exists_calls == 0);
    assert(prune_c.file_exists_calls == 0);
    furi_string_free(mixed_favs);

    furi_string_free(favs);
    mock_browser_reset(&browser);
    mock_storage_free(g_storage);
    g_storage = NULL;
    printf("PASS test_ipc_benchmark_100_entries\n");
}

int main(void) {
    test_count_and_is_favorite();
    test_read_single_stat_and_rescan();
    test_delete_rename_save();
    test_failure_safety();
    test_ipc_benchmark_100_entries();
    return 0;
}
