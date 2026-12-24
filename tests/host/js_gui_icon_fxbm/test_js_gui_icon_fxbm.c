#include <assert.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool g_fail_next_malloc = false;

static void* test_malloc(size_t size) {
    if(g_fail_next_malloc) {
        g_fail_next_malloc = false;
        return NULL;
    }
    return malloc(size);
}

#define malloc test_malloc
#include "applications/system/js_app/modules/js_gui/icon.c"
#undef malloc

struct Storage {
    bool open_succeeds;
    const uint8_t* data;
    size_t size;

    size_t record_open_count;
    size_t record_close_count;
    size_t alloc_count;
    size_t free_count;
    size_t open_count;
    size_t read_count;
};

struct File {
    Storage* storage;
    bool is_open;
    size_t offset;
};

struct mjs {
    Storage* storage;
    JsGuiIconInst* inst;
    const char* arg_path;
    bool had_error;
    mjs_err_t last_err;
    char error_msg[256];
    bool has_return;
    void* returned_ptr;
};

static Storage* g_active_storage = NULL;

static void write_le32(uint8_t* dst, uint32_t value) {
    dst[0] = (uint8_t)(value & 0xFFu);
    dst[1] = (uint8_t)((value >> 8) & 0xFFu);
    dst[2] = (uint8_t)((value >> 16) & 0xFFu);
    dst[3] = (uint8_t)((value >> 24) & 0xFFu);
}

static void
    fake_mjs_init(struct mjs* mjs, Storage* storage, JsGuiIconInst* inst, const char* arg_path) {
    memset(mjs, 0, sizeof(*mjs));
    mjs->storage = storage;
    mjs->inst = inst;
    mjs->arg_path = arg_path;
    g_active_storage = storage;
}

static JsGuiIconInst* test_inst_alloc(void) {
    JsGuiIconInst* inst = malloc(sizeof(JsGuiIconInst));
    assert(inst != NULL);
    FxbmIconWrapperList_init(inst->fxbm_list);
    return inst;
}

/* Furi stubs */
void* furi_record_open(const char* name) {
    assert(strcmp(name, RECORD_STORAGE) == 0);
    assert(g_active_storage != NULL);
    g_active_storage->record_open_count++;
    return g_active_storage;
}

void furi_record_close(const char* name) {
    assert(strcmp(name, RECORD_STORAGE) == 0);
    assert(g_active_storage != NULL);
    g_active_storage->record_close_count++;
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
    mjs->has_return = true;
    mjs->returned_ptr = (void*)(uintptr_t)v;
}

mjs_err_t mjs_prepend_errorf(struct mjs* mjs, mjs_err_t err, const char* fmt, ...) {
    mjs->had_error = true;
    mjs->last_err = err;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(mjs->error_msg, sizeof(mjs->error_msg), fmt, ap);
    va_end(ap);
    return err;
}

mjs_val_t mjs_mk_object(struct mjs* mjs) {
    UNUSED(mjs);
    return 1;
}

mjs_val_t mjs_mk_foreign(struct mjs* mjs, void* ptr) {
    UNUSED(mjs);
    return (mjs_val_t)(uintptr_t)ptr;
}

mjs_val_t mjs_get_this(struct mjs* mjs) {
    return (mjs_val_t)(uintptr_t)mjs->inst;
}

mjs_val_t mjs_get(struct mjs* mjs, mjs_val_t obj, const char* name, size_t name_len) {
    UNUSED(mjs);
    UNUSED(name_len);
    assert(strcmp(name, INST_PROP_NAME) == 0);
    return obj;
}

mjs_err_t mjs_set(struct mjs* mjs, mjs_val_t obj, const char* name, size_t name_len, mjs_val_t v) {
    UNUSED(mjs);
    UNUSED(obj);
    UNUSED(name);
    UNUSED(name_len);
    UNUSED(v);
    return MJS_OK;
}

void* mjs_get_ptr(struct mjs* mjs, mjs_val_t v) {
    UNUSED(mjs);
    return (void*)(uintptr_t)v;
}

/* Storage stubs matching storage_file_read chunked-until-EOF behavior */
File* storage_file_alloc(Storage* storage) {
    storage->alloc_count++;
    File* file = calloc(1, sizeof(File));
    assert(file != NULL);
    file->storage = storage;
    return file;
}

void storage_file_free(File* file) {
    assert(file != NULL);
    file->storage->free_count++;
    free(file);
}

bool storage_file_open(
    File* file,
    const char* path,
    FS_AccessMode access_mode,
    FS_OpenMode open_mode) {
    UNUSED(path);
    assert(access_mode == FSAM_READ);
    assert(open_mode == FSOM_OPEN_EXISTING);
    file->storage->open_count++;
    if(!file->storage->open_succeeds) {
        return false;
    }
    file->is_open = true;
    file->offset = 0;
    return true;
}

size_t storage_file_read(File* file, void* buff, size_t bytes_to_read) {
    assert(file != NULL && file->is_open);
    file->storage->read_count++;
    size_t remaining =
        (file->offset < file->storage->size) ? (file->storage->size - file->offset) : 0;
    size_t to_copy = (bytes_to_read < remaining) ? bytes_to_read : remaining;
    if(to_copy > 0) {
        memcpy(buff, file->storage->data + file->offset, to_copy);
        file->offset += to_copy;
    }
    return to_copy;
}

static void
    assert_rejected(const char* label, const uint8_t* data, size_t data_size, bool open_succeeds) {
    Storage storage = {
        .open_succeeds = open_succeeds,
        .data = data,
        .size = data_size,
    };
    JsGuiIconInst* inst = test_inst_alloc();
    struct mjs mjs;
    fake_mjs_init(&mjs, &storage, inst, "/ext/bad.fxbm");

    js_gui_icon_load_fxbm(&mjs);

    assert(mjs.had_error);
    assert(mjs.last_err == MJS_BAD_ARGS_ERROR);
    assert(strcmp(mjs.error_msg, "could not load .fxbm icon") == 0);
    assert(mjs.has_return);
    assert(mjs.returned_ptr == NULL);
    assert(storage.record_open_count == 1);
    assert(storage.record_close_count == 1);
    assert(storage.alloc_count == 1);
    assert(storage.free_count == 1);
    assert(FxbmIconWrapperList_empty_p(inst->fxbm_list));

    js_gui_icon_destroy(inst);
    printf("PASS reject: %s\n", label);
}

static void test_valid_icons(void) {
    /* 8x8 icon: expected_size = 8 */
    uint8_t buf_8x8[12 + 8];
    write_le32(buf_8x8 + 0, 8u + 8u);
    write_le32(buf_8x8 + 4, 8u);
    write_le32(buf_8x8 + 8, 8u);
    for(size_t i = 0; i < 8; i++) {
        buf_8x8[12 + i] = (uint8_t)(0xA0u + i);
    }

    Storage storage = {
        .open_succeeds = true,
        .data = buf_8x8,
        .size = sizeof(buf_8x8),
    };
    JsGuiIconInst* inst = test_inst_alloc();
    struct mjs mjs;
    fake_mjs_init(&mjs, &storage, inst, "/ext/valid_8x8.fxbm");

    js_gui_icon_load_fxbm(&mjs);

    assert(!mjs.had_error);
    assert(mjs.has_return);
    assert(mjs.returned_ptr != NULL);
    const Icon* icon = (const Icon*)mjs.returned_ptr;
    assert(icon->width == 8);
    assert(icon->height == 8);
    assert(icon->frame_count == 1);
    assert(icon->frame_rate == 1);
    assert(icon->frames != NULL);
    assert(icon->frames[0] != NULL);
    assert(icon->frames[0][0] == 0); /* is_compressed == false */
    assert(memcmp(icon->frames[0] + 1, buf_8x8 + 12, 8) == 0);
    assert(storage.record_open_count == 1);
    assert(storage.record_close_count == 1);
    assert(storage.alloc_count == 1);
    assert(storage.free_count == 1);
    js_gui_icon_destroy(inst);
    printf("PASS valid: 8x8\n");

    /* Non-byte-aligned 9x2 icon: ((9 + 7) / 8) * 2 = 4 bytes */
    uint8_t buf_9x2[12 + 4];
    write_le32(buf_9x2 + 0, 8u + 4u);
    write_le32(buf_9x2 + 4, 9u);
    write_le32(buf_9x2 + 8, 2u);
    buf_9x2[12] = 0x11;
    buf_9x2[13] = 0x22;
    buf_9x2[14] = 0x33;
    buf_9x2[15] = 0x44;

    storage = (Storage){
        .open_succeeds = true,
        .data = buf_9x2,
        .size = sizeof(buf_9x2),
    };
    inst = test_inst_alloc();
    fake_mjs_init(&mjs, &storage, inst, "/ext/valid_9x2.fxbm");
    js_gui_icon_load_fxbm(&mjs);
    assert(!mjs.had_error);
    icon = (const Icon*)mjs.returned_ptr;
    assert(icon != NULL);
    assert(icon->width == 9);
    assert(icon->height == 2);
    assert(memcmp(icon->frames[0] + 1, buf_9x2 + 12, 4) == 0);
    js_gui_icon_destroy(inst);
    printf("PASS valid: 9x2 non-byte-aligned\n");

    /* Full 128x64 display icon: 1024 bytes */
    uint8_t buf_128x64[12 + 1024];
    write_le32(buf_128x64 + 0, 8u + 1024u);
    write_le32(buf_128x64 + 4, 128u);
    write_le32(buf_128x64 + 8, 64u);
    memset(buf_128x64 + 12, 0x5Au, 1024);

    storage = (Storage){
        .open_succeeds = true,
        .data = buf_128x64,
        .size = sizeof(buf_128x64),
    };
    inst = test_inst_alloc();
    fake_mjs_init(&mjs, &storage, inst, "/ext/valid_128x64.fxbm");
    js_gui_icon_load_fxbm(&mjs);
    assert(!mjs.had_error);
    icon = (const Icon*)mjs.returned_ptr;
    assert(icon != NULL);
    assert(icon->width == 128);
    assert(icon->height == 64);
    assert(icon->frames[0][0] == 0);
    assert(icon->frames[0][1] == 0x5Au);
    assert(icon->frames[0][1024] == 0x5Au);
    js_gui_icon_destroy(inst);
    printf("PASS valid: 128x64\n");

    /* Maximum allowed dimensions: 256x256 (8192 bytes) */
    uint8_t* buf_max = malloc(12 + JS_GUI_ICON_FXBM_MAX_FRAME_SIZE);
    assert(buf_max != NULL);
    write_le32(buf_max + 0, 8u + (uint32_t)JS_GUI_ICON_FXBM_MAX_FRAME_SIZE);
    write_le32(buf_max + 4, JS_GUI_ICON_FXBM_MAX_WIDTH);
    write_le32(buf_max + 8, JS_GUI_ICON_FXBM_MAX_HEIGHT);
    memset(buf_max + 12, 0x3Cu, JS_GUI_ICON_FXBM_MAX_FRAME_SIZE);

    storage = (Storage){
        .open_succeeds = true,
        .data = buf_max,
        .size = 12 + JS_GUI_ICON_FXBM_MAX_FRAME_SIZE,
    };
    inst = test_inst_alloc();
    fake_mjs_init(&mjs, &storage, inst, "/ext/valid_max.fxbm");
    js_gui_icon_load_fxbm(&mjs);
    assert(!mjs.had_error);
    icon = (const Icon*)mjs.returned_ptr;
    assert(icon != NULL);
    assert(icon->width == JS_GUI_ICON_FXBM_MAX_WIDTH);
    assert(icon->height == JS_GUI_ICON_FXBM_MAX_HEIGHT);
    js_gui_icon_destroy(inst);
    free(buf_max);
    printf("PASS valid: 256x256 max boundary\n");
}

static void test_crafted_size_zero_underflow(void) {
    /* Exact ASan proof payload: size=0, width=8, height=8, 52 bytes 'A' */
    uint8_t crafted_buf[64];
    write_le32(crafted_buf + 0, 0u);
    write_le32(crafted_buf + 4, 8u);
    write_le32(crafted_buf + 8, 8u);
    memset(crafted_buf + 12, 'A', 52);

    assert_rejected(
        "size=0 underflow (ASan proof payload)", crafted_buf, sizeof(crafted_buf), true);
}

static void test_malformed_headers(void) {
    uint8_t buf[64];
    memset(buf, 0x41, sizeof(buf));

    /* size = 7 (underflow boundary) */
    write_le32(buf + 0, 7u);
    write_le32(buf + 4, 8u);
    write_le32(buf + 8, 8u);
    assert_rejected("size=7 underflow boundary", buf, sizeof(buf), true);

    /* size = 8 (zero-byte frame) */
    write_le32(buf + 0, 8u);
    write_le32(buf + 4, 8u);
    write_le32(buf + 8, 8u);
    assert_rejected("size=8 zero-byte frame", buf, sizeof(buf), true);

    /* size = 0xFFFFFFFF (32-bit wraparound after adding sizeof(FxbmIconWrapper)) */
    write_le32(buf + 0, 0xFFFFFFFFu);
    write_le32(buf + 4, 8u);
    write_le32(buf + 8, 8u);
    assert_rejected("size=0xFFFFFFFF addition wraparound", buf, sizeof(buf), true);

    /* Oversized frame_size (MAX_FRAME_SIZE + 1) */
    write_le32(buf + 0, 8u + (uint32_t)JS_GUI_ICON_FXBM_MAX_FRAME_SIZE + 1u);
    write_le32(buf + 4, 8u);
    write_le32(buf + 8, 8u);
    assert_rejected("oversized frame_size", buf, sizeof(buf), true);

    /* Zero width */
    write_le32(buf + 0, 8u + 8u);
    write_le32(buf + 4, 0u);
    write_le32(buf + 8, 8u);
    assert_rejected("width=0", buf, sizeof(buf), true);

    /* Zero height */
    write_le32(buf + 0, 8u + 8u);
    write_le32(buf + 4, 8u);
    write_le32(buf + 8, 0u);
    assert_rejected("height=0", buf, sizeof(buf), true);

    /* Width exceeding max */
    write_le32(buf + 0, 8u + 64u);
    write_le32(buf + 4, JS_GUI_ICON_FXBM_MAX_WIDTH + 1u);
    write_le32(buf + 8, 1u);
    assert_rejected("width > MAX_WIDTH", buf, sizeof(buf), true);

    /* Height exceeding max */
    write_le32(buf + 0, 8u + 64u);
    write_le32(buf + 4, 1u);
    write_le32(buf + 8, JS_GUI_ICON_FXBM_MAX_HEIGHT + 1u);
    assert_rejected("height > MAX_HEIGHT", buf, sizeof(buf), true);

    /* Width exceeding UINT16_MAX (would truncate in FURI_CONST_ASSIGN) */
    write_le32(buf + 0, 8u + 8u);
    write_le32(buf + 4, 0x00010008u);
    write_le32(buf + 8, 8u);
    assert_rejected("width > UINT16_MAX", buf, sizeof(buf), true);

    /* Height exceeding UINT16_MAX */
    write_le32(buf + 0, 8u + 8u);
    write_le32(buf + 4, 8u);
    write_le32(buf + 8, 0x00010008u);
    assert_rejected("height > UINT16_MAX", buf, sizeof(buf), true);

    /* Dimensions require more bytes than frame_size (16x8 needs 16, frame_size=15) */
    write_le32(buf + 0, 8u + 15u);
    write_le32(buf + 4, 16u);
    write_le32(buf + 8, 8u);
    assert_rejected("frame_size < expected_size (16x8, frame_size=15)", buf, sizeof(buf), true);

    /* Non-byte-aligned width requires more bytes than frame_size (9x2 needs 4, frame_size=3) */
    write_le32(buf + 0, 8u + 3u);
    write_le32(buf + 4, 9u);
    write_le32(buf + 8, 2u);
    assert_rejected("frame_size < expected_size (9x2, frame_size=3)", buf, sizeof(buf), true);
}

static void test_truncated_and_io_errors(void) {
    /* File open failure */
    assert_rejected("storage_file_open failure", NULL, 0, false);

    /* Truncated header (< 12 bytes) */
    uint8_t short_hdr[11] = {0};
    assert_rejected("truncated header (11 bytes)", short_hdr, sizeof(short_hdr), true);

    /* Truncated frame payload (header claims 8 bytes, only 4 available) */
    uint8_t short_body[12 + 4];
    write_le32(short_body + 0, 8u + 8u);
    write_le32(short_body + 4, 8u);
    write_le32(short_body + 8, 8u);
    memset(short_body + 12, 0xFF, 4);
    assert_rejected("truncated frame payload", short_body, sizeof(short_body), true);
}

static void test_malloc_failure(void) {
    uint8_t valid_buf[12 + 8];
    write_le32(valid_buf + 0, 8u + 8u);
    write_le32(valid_buf + 4, 8u);
    write_le32(valid_buf + 8, 8u);
    memset(valid_buf + 12, 0xCC, 8);

    g_fail_next_malloc = true;
    assert_rejected("malloc returns NULL", valid_buf, sizeof(valid_buf), true);
    assert(!g_fail_next_malloc);
}

int main(void) {
    test_valid_icons();
    test_crafted_size_zero_underflow();
    test_malformed_headers();
    test_truncated_and_io_errors();
    test_malloc_failure();
    return 0;
}
