#include <assert.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "applications/system/js_app/modules/js_storage.c"

typedef struct {
    const char* name;
    bool is_dir;
    uint64_t size;
} MockDirEntry;

struct Storage {
    bool open_succeeds;
    FS_Error timestamp_status;
    uint32_t volume_timestamp;
    const MockDirEntry* entries;
    size_t entry_count;

    size_t alloc_count;
    size_t free_count;
    size_t open_ipc_count;
    size_t read_ipc_count;
    size_t timestamp_ipc_count;
    size_t close_ipc_count;
    size_t furi_string_alloc_count;
    char last_timestamp_path[256];
};

struct File {
    Storage* storage;
    bool is_open;
    size_t index;
};

typedef enum {
    FakeValUndefined = 0,
    FakeValBool,
    FakeValNumber,
    FakeValString,
    FakeValObject,
    FakeValArray,
    FakeValForeign,
} FakeValKind;

typedef struct {
    char* key;
    mjs_val_t val;
} FakeProp;

typedef struct {
    FakeValKind kind;
    bool b;
    double num;
    char* str;
    void* ptr;
    FakeProp* props;
    size_t prop_count;
    mjs_val_t* items;
    size_t item_count;
} FakeVal;

struct mjs {
    Storage* storage;
    const char* arg_path;
    mjs_val_t ret_val;
    FakeVal* pool;
    size_t pool_count;
    size_t pool_cap;
};

static mjs_val_t fake_mjs_add_val(struct mjs* mjs, FakeVal v) {
    if(mjs->pool_count == mjs->pool_cap) {
        size_t new_cap = mjs->pool_cap ? mjs->pool_cap * 2 : 64;
        FakeVal* new_pool = realloc(mjs->pool, new_cap * sizeof(FakeVal));
        assert(new_pool != NULL);
        mjs->pool = new_pool;
        mjs->pool_cap = new_cap;
    }
    mjs->pool[mjs->pool_count] = v;
    return (mjs_val_t)(++mjs->pool_count);
}

static FakeVal* fake_mjs_get_val(struct mjs* mjs, mjs_val_t handle) {
    assert(handle > 0 && handle <= mjs->pool_count);
    return &mjs->pool[handle - 1];
}

static void fake_mjs_init(struct mjs* mjs, Storage* storage, const char* arg_path) {
    memset(mjs, 0, sizeof(*mjs));
    mjs->storage = storage;
    mjs->arg_path = arg_path;
}

static void fake_mjs_cleanup(struct mjs* mjs) {
    for(size_t i = 0; i < mjs->pool_count; i++) {
        free(mjs->pool[i].str);
        for(size_t j = 0; j < mjs->pool[i].prop_count; j++) {
            free(mjs->pool[i].props[j].key);
        }
        free(mjs->pool[i].props);
        free(mjs->pool[i].items);
    }
    free(mjs->pool);
    memset(mjs, 0, sizeof(*mjs));
}

static mjs_val_t fake_obj_get(struct mjs* mjs, mjs_val_t obj_h, const char* key) {
    FakeVal* obj = fake_mjs_get_val(mjs, obj_h);
    assert(obj->kind == FakeValObject);
    for(size_t i = 0; i < obj->prop_count; i++) {
        if(strcmp(obj->props[i].key, key) == 0) {
            return obj->props[i].val;
        }
    }
    return MJS_UNDEFINED;
}

/* Furi stubs */
FuriString* furi_string_alloc(void) {
    FuriString* s = calloc(1, sizeof(FuriString));
    assert(s != NULL);
    return s;
}

const char* furi_string_get_cstr(const FuriString* str) {
    return (str && str->data) ? str->data : "";
}

void furi_string_free(FuriString* str) {
    if(!str) return;
    free(str->data);
    free(str);
}

void* furi_record_open(const char* name) {
    UNUSED(name);
    return NULL;
}

void furi_record_close(const char* name) {
    UNUSED(name);
}

/* js_value stubs */
size_t js_value_buffer_size(const JsValueParseDeclaration declaration) {
    UNUSED(declaration);
    return 1;
}

JsValueParseStatus js_value_parse(
    struct mjs* mjs,
    const JsValueParseDeclaration declaration,
    JsValueParseFlag flags,
    mjs_val_t* buffer,
    size_t buf_size,
    mjs_val_t* source,
    size_t n_c_vals,
    ...) {
    UNUSED(declaration);
    UNUSED(flags);
    UNUSED(buffer);
    UNUSED(buf_size);
    UNUSED(source);
    assert(n_c_vals == 1);
    va_list ap;
    va_start(ap, n_c_vals);
    const char** out_path = va_arg(ap, const char**);
    *out_path = mjs->arg_path;
    va_end(ap);
    return JsValueParseStatusOk;
}

/* mJS stubs */
void mjs_return(struct mjs* mjs, mjs_val_t v) {
    mjs->ret_val = v;
}

mjs_err_t mjs_prepend_errorf(struct mjs* mjs, mjs_err_t err, const char* fmt, ...) {
    UNUSED(mjs);
    UNUSED(fmt);
    return err;
}

mjs_val_t mjs_mk_boolean(struct mjs* mjs, bool v) {
    FakeVal fv = {.kind = FakeValBool, .b = v};
    return fake_mjs_add_val(mjs, fv);
}

mjs_val_t mjs_mk_number(struct mjs* mjs, double v) {
    FakeVal fv = {.kind = FakeValNumber, .num = v};
    return fake_mjs_add_val(mjs, fv);
}

mjs_val_t mjs_mk_string(struct mjs* mjs, const char* str, size_t len, bool copy) {
    UNUSED(copy);
    size_t actual_len = (len == (size_t)~0) ? strlen(str) : len;
    char* dup = malloc(actual_len + 1);
    assert(dup != NULL);
    memcpy(dup, str, actual_len);
    dup[actual_len] = '\0';
    FakeVal fv = {.kind = FakeValString, .str = dup};
    return fake_mjs_add_val(mjs, fv);
}

mjs_val_t mjs_mk_array_buf(struct mjs* mjs, char* buf, size_t len) {
    UNUSED(mjs);
    UNUSED(buf);
    UNUSED(len);
    return MJS_UNDEFINED;
}

mjs_val_t mjs_mk_object(struct mjs* mjs) {
    FakeVal fv = {.kind = FakeValObject};
    return fake_mjs_add_val(mjs, fv);
}

mjs_val_t mjs_mk_array(struct mjs* mjs) {
    FakeVal fv = {.kind = FakeValArray};
    return fake_mjs_add_val(mjs, fv);
}

mjs_val_t mjs_mk_foreign(struct mjs* mjs, void* ptr) {
    FakeVal fv = {.kind = FakeValForeign, .ptr = ptr};
    return fake_mjs_add_val(mjs, fv);
}

mjs_err_t mjs_array_push(struct mjs* mjs, mjs_val_t arr_h, mjs_val_t v) {
    FakeVal* arr = fake_mjs_get_val(mjs, arr_h);
    assert(arr->kind == FakeValArray);
    mjs_val_t* new_items = realloc(arr->items, (arr->item_count + 1) * sizeof(mjs_val_t));
    assert(new_items != NULL);
    arr->items = new_items;
    arr->items[arr->item_count++] = v;
    return MJS_OK;
}

bool mjs_is_string(mjs_val_t v) {
    UNUSED(v);
    return false;
}

bool mjs_is_array_buf(mjs_val_t v) {
    UNUSED(v);
    return false;
}

const char* mjs_get_string(struct mjs* mjs, mjs_val_t* v, size_t* len) {
    UNUSED(mjs);
    UNUSED(v);
    UNUSED(len);
    return "";
}

char* mjs_array_buf_get_ptr(struct mjs* mjs, mjs_val_t v, size_t* len) {
    UNUSED(mjs);
    UNUSED(v);
    UNUSED(len);
    return NULL;
}

mjs_val_t mjs_get_this(struct mjs* mjs) {
    return mjs_mk_foreign(mjs, mjs->storage);
}

mjs_val_t mjs_get(struct mjs* mjs, mjs_val_t obj, const char* name, size_t name_len) {
    UNUSED(name_len);
    if(strcmp(name, INST_PROP_NAME) == 0) {
        return obj;
    }
    return fake_obj_get(mjs, obj, name);
}

mjs_err_t
    mjs_set(struct mjs* mjs, mjs_val_t obj_h, const char* name, size_t name_len, mjs_val_t v) {
    FakeVal* obj = fake_mjs_get_val(mjs, obj_h);
    assert(obj->kind == FakeValObject);
    size_t klen = (name_len == (size_t)~0) ? strlen(name) : name_len;
    char* key = malloc(klen + 1);
    assert(key != NULL);
    memcpy(key, name, klen);
    key[klen] = '\0';
    FakeProp* new_props = realloc(obj->props, (obj->prop_count + 1) * sizeof(FakeProp));
    assert(new_props != NULL);
    obj->props = new_props;
    obj->props[obj->prop_count++] = (FakeProp){.key = key, .val = v};
    return MJS_OK;
}

int mjs_del(struct mjs* mjs, mjs_val_t obj, const char* name, size_t name_len) {
    UNUSED(mjs);
    UNUSED(obj);
    UNUSED(name);
    UNUSED(name_len);
    return 0;
}

void* mjs_get_ptr(struct mjs* mjs, mjs_val_t v) {
    FakeVal* fv = fake_mjs_get_val(mjs, v);
    assert(fv->kind == FakeValForeign);
    return fv->ptr;
}

/* Storage stubs with IPC and handle accounting */
File* storage_file_alloc(Storage* storage) {
    storage->alloc_count++;
    File* f = calloc(1, sizeof(File));
    assert(f != NULL);
    f->storage = storage;
    return f;
}

void storage_file_free(File* file) {
    assert(file != NULL);
    Storage* storage = file->storage;
    if(file->is_open) {
        storage->close_ipc_count++;
        file->is_open = false;
    }
    storage->free_count++;
    free(file);
}

bool storage_dir_open(File* file, const char* path) {
    UNUSED(path);
    Storage* storage = file->storage;
    storage->open_ipc_count++;
    if(!storage->open_succeeds) {
        return false;
    }
    file->is_open = true;
    file->index = 0;
    return true;
}

bool storage_dir_read(File* file, FileInfo* fileinfo, char* name, uint16_t name_length) {
    Storage* storage = file->storage;
    assert(file->is_open);
    storage->read_ipc_count++;
    if(file->index >= storage->entry_count) {
        return false;
    }
    const MockDirEntry* e = &storage->entries[file->index++];
    fileinfo->flags = e->is_dir ? FSF_DIRECTORY : 0;
    fileinfo->size = e->size;
    snprintf(name, name_length, "%s", e->name);
    return true;
}

FS_Error storage_common_timestamp(Storage* storage, const char* path, uint32_t* timestamp) {
    storage->timestamp_ipc_count++;
    snprintf(storage->last_timestamp_path, sizeof(storage->last_timestamp_path), "%s", path);
    if(storage->timestamp_status != FSE_OK) {
        return storage->timestamp_status;
    }
    *timestamp = storage->volume_timestamp;
    return FSE_OK;
}

/* Unused storage stubs referenced by other functions in js_storage.c */
bool storage_file_open(
    File* file,
    const char* path,
    FS_AccessMode access_mode,
    FS_OpenMode open_mode) {
    UNUSED(file);
    UNUSED(path);
    UNUSED(access_mode);
    UNUSED(open_mode);
    return false;
}
bool storage_file_close(File* file) {
    UNUSED(file);
    return false;
}
bool storage_file_is_open(File* file) {
    UNUSED(file);
    return false;
}
size_t storage_file_read(File* file, void* buff, size_t bytes_to_read) {
    UNUSED(file);
    UNUSED(buff);
    UNUSED(bytes_to_read);
    return 0;
}
size_t storage_file_write(File* file, const void* buff, size_t bytes_to_write) {
    UNUSED(file);
    UNUSED(buff);
    UNUSED(bytes_to_write);
    return 0;
}
bool storage_file_seek(File* file, uint32_t offset, bool from_start) {
    UNUSED(file);
    UNUSED(offset);
    UNUSED(from_start);
    return false;
}
uint64_t storage_file_tell(File* file) {
    UNUSED(file);
    return 0;
}
bool storage_file_truncate(File* file) {
    UNUSED(file);
    return false;
}
uint64_t storage_file_size(File* file) {
    UNUSED(file);
    return 0;
}
bool storage_file_eof(File* file) {
    UNUSED(file);
    return true;
}
bool storage_file_copy_to_file(File* source, File* destination, size_t size) {
    UNUSED(source);
    UNUSED(destination);
    UNUSED(size);
    return false;
}
bool storage_file_exists(Storage* storage, const char* path) {
    UNUSED(storage);
    UNUSED(path);
    return false;
}
bool storage_dir_exists(Storage* storage, const char* path) {
    UNUSED(storage);
    UNUSED(path);
    return false;
}
bool storage_simply_mkdir(Storage* storage, const char* path) {
    UNUSED(storage);
    UNUSED(path);
    return false;
}
bool storage_simply_remove(Storage* storage, const char* path) {
    UNUSED(storage);
    UNUSED(path);
    return false;
}
bool storage_simply_remove_recursive(Storage* storage, const char* path) {
    UNUSED(storage);
    UNUSED(path);
    return false;
}
bool storage_common_exists(Storage* storage, const char* path) {
    UNUSED(storage);
    UNUSED(path);
    return false;
}
FS_Error storage_common_stat(Storage* storage, const char* path, FileInfo* fileinfo) {
    UNUSED(storage);
    UNUSED(path);
    UNUSED(fileinfo);
    return FSE_NOT_EXIST;
}
FS_Error storage_common_rename(Storage* storage, const char* old_path, const char* new_path) {
    UNUSED(storage);
    UNUSED(old_path);
    UNUSED(new_path);
    return FSE_NOT_IMPLEMENTED;
}
FS_Error storage_common_copy(Storage* storage, const char* old_path, const char* new_path) {
    UNUSED(storage);
    UNUSED(old_path);
    UNUSED(new_path);
    return FSE_NOT_IMPLEMENTED;
}
FS_Error storage_common_fs_info(
    Storage* storage,
    const char* fs_path,
    uint64_t* total_space,
    uint64_t* free_space) {
    UNUSED(storage);
    UNUSED(fs_path);
    UNUSED(total_space);
    UNUSED(free_space);
    return FSE_NOT_IMPLEMENTED;
}
bool storage_common_equivalent_path(Storage* storage, const char* path1, const char* path2) {
    UNUSED(storage);
    UNUSED(path1);
    UNUSED(path2);
    return false;
}
bool storage_common_is_subdir(Storage* storage, const char* it, const char* subdir) {
    UNUSED(storage);
    UNUSED(it);
    UNUSED(subdir);
    return false;
}
void storage_get_next_filename(
    Storage* storage,
    const char* dirname,
    const char* filename,
    const char* fileextension,
    FuriString* nextfilename,
    uint8_t max_len) {
    UNUSED(storage);
    UNUSED(dirname);
    UNUSED(filename);
    UNUSED(fileextension);
    UNUSED(nextfilename);
    UNUSED(max_len);
}
FS_Error storage_virtual_init(Storage* storage, File* image) {
    UNUSED(storage);
    UNUSED(image);
    return FSE_NOT_IMPLEMENTED;
}
FS_Error storage_virtual_mount(Storage* storage) {
    UNUSED(storage);
    return FSE_NOT_IMPLEMENTED;
}
FS_Error storage_virtual_quit(Storage* storage) {
    UNUSED(storage);
    return FSE_NOT_IMPLEMENTED;
}

static size_t total_ipc_calls(const Storage* storage) {
    return storage->open_ipc_count + storage->read_ipc_count + storage->timestamp_ipc_count +
           storage->close_ipc_count;
}

static void test_multi_entry_directory(void) {
    const MockDirEntry entries[] = {
        {"alpha.txt", false, 13},  {"subdir", true, 0},        {"beta.bin", false, 4096},
        {"gamma.js", false, 512},  {"delta.sub", false, 1024}, {"epsilon", true, 0},
        {"zeta.nfc", false, 2048}, {"eta.ir", false, 256},     {"theta.rfid", false, 64},
        {"iota.txt", false, 1},    {"kappa.txt", false, 2},    {"lambda.txt", false, 3},
        {"mu.txt", false, 4},      {"nu.txt", false, 5},       {"xi.txt", false, 6},
        {"omicron.txt", false, 7}, {"pi.txt", false, 8},       {"rho.txt", false, 9},
        {"sigma.txt", false, 10},  {"tau.txt", false, 11},
    };
    const size_t n = COUNT_OF(entries);

    Storage storage = {
        .open_succeeds = true,
        .timestamp_status = FSE_OK,
        .volume_timestamp = 1735000000U,
        .entries = entries,
        .entry_count = n,
    };

    struct mjs mjs;
    fake_mjs_init(&mjs, &storage, "/ext/apps_data/js_test");

    js_storage_read_directory(&mjs);

    assert(storage.alloc_count == 1);
    assert(storage.free_count == 1);
    assert(storage.open_ipc_count == 1);
    assert(storage.timestamp_ipc_count == 1);
    assert(storage.read_ipc_count == n + 1);
    assert(storage.close_ipc_count == 1);
    assert(total_ipc_calls(&storage) == n + 4);
    assert(strcmp(storage.last_timestamp_path, "/ext/apps_data/js_test") == 0);

    FakeVal* arr = fake_mjs_get_val(&mjs, mjs.ret_val);
    assert(arr->kind == FakeValArray);
    assert(arr->item_count == n);

    for(size_t i = 0; i < n; i++) {
        mjs_val_t obj_h = arr->items[i];
        FakeVal* p = fake_mjs_get_val(&mjs, fake_obj_get(&mjs, obj_h, "path"));
        FakeVal* is_dir = fake_mjs_get_val(&mjs, fake_obj_get(&mjs, obj_h, "isDirectory"));
        FakeVal* sz = fake_mjs_get_val(&mjs, fake_obj_get(&mjs, obj_h, "size"));
        FakeVal* ts = fake_mjs_get_val(&mjs, fake_obj_get(&mjs, obj_h, "timestamp"));

        assert(p->kind == FakeValString && strcmp(p->str, entries[i].name) == 0);
        assert(is_dir->kind == FakeValBool && is_dir->b == entries[i].is_dir);
        assert(sz->kind == FakeValNumber && sz->num == (double)entries[i].size);
        assert(ts->kind == FakeValNumber && ts->num == (double)storage.volume_timestamp);
    }

    printf(
        "PASS multi_entry (N=%zu): IPC=%zu (baseline 2N+3=%zu, saved=%zu timestamp IPCs)\n",
        n,
        total_ipc_calls(&storage),
        2 * n + 3,
        (2 * n + 3) - total_ipc_calls(&storage));
    fake_mjs_cleanup(&mjs);
}

static void test_empty_directory(void) {
    Storage storage = {
        .open_succeeds = true,
        .timestamp_status = FSE_OK,
        .volume_timestamp = 1735000001U,
        .entries = NULL,
        .entry_count = 0,
    };

    struct mjs mjs;
    fake_mjs_init(&mjs, &storage, "/ext/empty_dir");

    js_storage_read_directory(&mjs);

    assert(storage.alloc_count == 1);
    assert(storage.free_count == 1);
    assert(storage.open_ipc_count == 1);
    assert(storage.timestamp_ipc_count == 1);
    assert(storage.read_ipc_count == 1);
    assert(storage.close_ipc_count == 1);
    assert(total_ipc_calls(&storage) == 4);

    FakeVal* arr = fake_mjs_get_val(&mjs, mjs.ret_val);
    assert(arr->kind == FakeValArray);
    assert(arr->item_count == 0);

    printf("PASS empty_directory (N=0): IPC=%zu\n", total_ipc_calls(&storage));
    fake_mjs_cleanup(&mjs);
}

static void test_missing_directory_frees_handle(void) {
    Storage storage = {
        .open_succeeds = false,
        .timestamp_status = FSE_OK,
        .volume_timestamp = 1735000002U,
    };

    struct mjs mjs;
    fake_mjs_init(&mjs, &storage, "/ext/does_not_exist");

    js_storage_read_directory(&mjs);

    assert(mjs.ret_val == MJS_UNDEFINED);
    assert(storage.alloc_count == 1);
    assert(storage.free_count == 1);
    assert(storage.open_ipc_count == 1);
    assert(storage.timestamp_ipc_count == 0);
    assert(storage.read_ipc_count == 0);
    assert(storage.close_ipc_count == 0);

    printf("PASS missing_directory: returns undefined, zero handle leak\n");
    fake_mjs_cleanup(&mjs);
}

static void test_timestamp_error_frees_handle(void) {
    const MockDirEntry entries[] = {{"file.txt", false, 42}};
    Storage storage = {
        .open_succeeds = true,
        .timestamp_status = FSE_INTERNAL,
        .volume_timestamp = 0,
        .entries = entries,
        .entry_count = 1,
    };

    struct mjs mjs;
    fake_mjs_init(&mjs, &storage, "/ext/broken_ts");

    js_storage_read_directory(&mjs);

    assert(mjs.ret_val == MJS_UNDEFINED);
    assert(storage.alloc_count == 1);
    assert(storage.free_count == 1);
    assert(storage.open_ipc_count == 1);
    assert(storage.timestamp_ipc_count == 1);
    assert(storage.read_ipc_count == 0);
    assert(storage.close_ipc_count == 1);

    printf("PASS timestamp_error: returns undefined, closes and frees dir handle\n");
    fake_mjs_cleanup(&mjs);
}

int main(void) {
    test_multi_entry_directory();
    test_empty_directory();
    test_missing_directory_frees_handle();
    test_timestamp_error_frees_handle();
    return 0;
}
