// Host test for desktop service host management API:
// host_auth_list_hosts, host_auth_revoke_host, host_auth_forget_all, host_auth_is_enrolled
// Compiles host_auth.c, host_auth_state.c, and host_auth_core.c with in-memory storage,
// RTC, crypto enclave, mutex, and thread stubs under ASan + UBSan.

#include "host_auth.h"
#include "host_auth_core.h"

#include <furi.h>
#include <furi_hal_stub.h>
#include <gui/elements.h>
#include <gui/gui.h>
#include <gui/view_port.h>
#include <input/input.h>
#include <mbedtls/sha256.h>
#include <notification/notification_messages.h>
#include <storage/storage.h>

static int checks = 0;
static int failures = 0;

#define CHECK(cond)                                                         \
    do {                                                                    \
        checks++;                                                           \
        if(!(cond)) {                                                       \
            failures++;                                                     \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        }                                                                   \
    } while(0)

// =============
// Stub state
// =============

struct FuriMutex {
    int lock_depth;
    int acquire_count;
    int release_count;
};

struct FuriThread {
    FuriThreadCallback callback;
    void* context;
    uint32_t stack_size;
    bool started;
};

static FuriMutex* g_last_mutex = NULL;
static uint32_t g_last_thread_stack = 0;
static uint32_t g_rtc_regs[16];
static uint32_t g_rng = 0x12345678u;
static bool g_enclave_ok = true;

// In-memory 2-file storage for .hostauth.keys and .hostauth.tmp
typedef struct {
    bool exists;
    uint8_t data[HOST_AUTH_FILE_LEN * 2];
    size_t len;
} MemFile;

static MemFile g_main_file;
static MemFile g_tmp_file;

struct File {
    MemFile* target;
    size_t pos;
    bool open;
    bool write_mode;
};

static MemFile* resolve_path(const char* path) {
    if(strcmp(path, HOST_AUTH_KEYS_PATH) == 0) return &g_main_file;
    if(strcmp(path, HOST_AUTH_KEYS_TMP_PATH) == 0) return &g_tmp_file;
    return NULL;
}

// =============
// Furi stubs
// =============

FuriMutex* furi_mutex_alloc(FuriMutexType type) {
    UNUSED(type);
    FuriMutex* m = calloc(1, sizeof(FuriMutex));
    g_last_mutex = m;
    return m;
}
void furi_mutex_free(FuriMutex* mutex) {
    free(mutex);
}
FuriStatus furi_mutex_acquire(FuriMutex* mutex, uint32_t timeout) {
    UNUSED(timeout);
    assert(mutex->lock_depth == 0);
    mutex->lock_depth++;
    mutex->acquire_count++;
    return FuriStatusOk;
}
FuriStatus furi_mutex_release(FuriMutex* mutex) {
    assert(mutex->lock_depth == 1);
    mutex->lock_depth--;
    mutex->release_count++;
    return FuriStatusOk;
}

FuriThread* furi_thread_alloc_ex(
    const char* name,
    uint32_t stack_size,
    FuriThreadCallback callback,
    void* context) {
    UNUSED(name);
    FuriThread* t = calloc(1, sizeof(FuriThread));
    t->stack_size = stack_size;
    t->callback = callback;
    t->context = context;
    g_last_thread_stack = stack_size;
    return t;
}
void furi_thread_start(FuriThread* thread) {
    thread->started = true;
    thread->callback(thread->context);
}
void furi_thread_join(FuriThread* thread) {
    assert(thread->started);
}
void furi_thread_free(FuriThread* thread) {
    free(thread);
}

void* furi_record_open(const char* name) {
    UNUSED(name);
    static int dummy;
    return &dummy;
}
void furi_record_close(const char* name) {
    UNUSED(name);
}
void furi_delay_ms(uint32_t ms) {
    UNUSED(ms);
}
uint32_t furi_get_tick(void) {
    return 0;
}
uint32_t furi_ms_to_ticks(uint32_t ms) {
    return ms;
}
FuriMessageQueue* furi_message_queue_alloc(uint32_t c, uint32_t s) {
    UNUSED(c);
    UNUSED(s);
    return NULL;
}
void furi_message_queue_free(FuriMessageQueue* q) {
    UNUSED(q);
}
FuriStatus furi_message_queue_put(FuriMessageQueue* q, const void* m, uint32_t t) {
    UNUSED(q);
    UNUSED(m);
    UNUSED(t);
    return FuriStatusOk;
}
FuriStatus furi_message_queue_get(FuriMessageQueue* q, void* m, uint32_t t) {
    UNUSED(q);
    UNUSED(m);
    UNUSED(t);
    return FuriStatusError;
}
FuriString* furi_string_alloc_set_str(const char* cstr) {
    UNUSED(cstr);
    return NULL;
}
void furi_string_free(FuriString* s) {
    UNUSED(s);
}
const char* furi_string_get_cstr(const FuriString* s) {
    UNUSED(s);
    return "";
}
size_t furi_string_size(const FuriString* s) {
    UNUSED(s);
    return 0;
}

// Storage stubs
static bool g_sd_missing = false;

FS_Error storage_sd_status(Storage* s) {
    (void)s;
    return g_sd_missing ? FSE_INTERNAL : FSE_OK;
}

bool storage_file_exists(Storage* s, const char* path) {
    if(g_sd_missing) return false;
    UNUSED(s);
    MemFile* f = resolve_path(path);
    return f && f->exists;
}
File* storage_file_alloc(Storage* s) {
    UNUSED(s);
    return calloc(1, sizeof(File));
}
void storage_file_free(File* file) {
    free(file);
}
bool storage_file_open(File* file, const char* path, FS_AccessMode access, FS_OpenMode open) {
    MemFile* f = resolve_path(path);
    if(!f) return false;
    if(open == FSOM_OPEN_EXISTING && !f->exists) return false;
    if(open == FSOM_CREATE_ALWAYS) {
        f->exists = true;
        f->len = 0;
    }
    file->target = f;
    file->pos = 0;
    file->open = true;
    file->write_mode = (access == FSAM_WRITE);
    return true;
}
bool storage_file_close(File* file) {
    file->open = false;
    return true;
}
uint64_t storage_file_size(File* file) {
    return file->open ? file->target->len : 0;
}
size_t storage_file_read(File* file, void* buff, size_t bytes) {
    if(!file->open) return 0;
    size_t avail = file->target->len - file->pos;
    if(bytes > avail) bytes = avail;
    memcpy(buff, file->target->data + file->pos, bytes);
    file->pos += bytes;
    return bytes;
}
size_t storage_file_write(File* file, const void* buff, size_t bytes) {
    if(!file->open || !file->write_mode) return 0;
    if(file->pos + bytes > sizeof(file->target->data)) return 0;
    memcpy(file->target->data + file->pos, buff, bytes);
    file->pos += bytes;
    if(file->pos > file->target->len) file->target->len = file->pos;
    return bytes;
}
bool storage_file_sync(File* file) {
    return file->open;
}
bool storage_common_remove(Storage* s, const char* path) {
    UNUSED(s);
    MemFile* f = resolve_path(path);
    if(!f || !f->exists) return false;
    f->exists = false;
    f->len = 0;
    return true;
}
FS_Error storage_common_rename(Storage* s, const char* old_path, const char* new_path) {
    UNUSED(s);
    MemFile* src = resolve_path(old_path);
    MemFile* dst = resolve_path(new_path);
    if(!src || !dst || !src->exists) return FSE_INTERNAL;
    *dst = *src;
    src->exists = false;
    src->len = 0;
    return FSE_OK;
}

// HAL stubs
bool furi_hal_bt_is_alive(void) {
    return g_enclave_ok;
}
bool furi_hal_crypto_enclave_ensure_key(uint8_t slot) {
    UNUSED(slot);
    return g_enclave_ok;
}
bool furi_hal_crypto_enclave_load_key(uint8_t slot, const uint8_t* iv) {
    UNUSED(slot);
    UNUSED(iv);
    return g_enclave_ok;
}
bool furi_hal_crypto_enclave_unload_key(uint8_t slot) {
    UNUSED(slot);
    return true;
}
bool furi_hal_crypto_encrypt(const uint8_t* input, uint8_t* output, size_t size) {
    if(!g_enclave_ok) return false;
    memset(output, 0, size);
    // Deterministic 16-byte MAC placed in the final 16 bytes of output
    uint8_t hash[32];
    mbedtls_sha256(input, size, hash, 0);
    memcpy(output + size - HOST_AUTH_MAC_LEN, hash, HOST_AUTH_MAC_LEN);
    return true;
}
uint32_t furi_hal_random_get(void) {
    g_rng = g_rng * 1664525u + 1013904223u;
    return g_rng;
}
void furi_hal_random_fill_buf(uint8_t* buf, uint32_t len) {
    for(uint32_t i = 0; i < len; i++)
        buf[i] = (uint8_t)furi_hal_random_get();
}
uint32_t furi_hal_rtc_get_register(FuriHalRtcRegister reg) {
    return g_rtc_regs[reg];
}
void furi_hal_rtc_set_register(FuriHalRtcRegister reg, uint32_t value) {
    g_rtc_regs[reg] = value;
}
uint32_t furi_hal_rtc_get_timestamp(void) {
    return 1000;
}
const uint8_t* furi_hal_version_uid(void) {
    static const uint8_t uid[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    return uid;
}

// Unused GUI/Notification/Desktop stubs referenced by host_auth.c CLI paths
const NotificationSequence sequence_display_backlight_on = {0};
const NotificationSequence sequence_single_vibro = {0};
const NotificationSequence sequence_error = {0};
void notification_message(NotificationApp* a, const NotificationSequence* s) {
    UNUSED(a);
    UNUSED(s);
}
void gui_add_view_port(Gui* g, ViewPort* v, GuiLayer l) {
    UNUSED(g);
    UNUSED(v);
    UNUSED(l);
}
void gui_remove_view_port(Gui* g, ViewPort* v) {
    UNUSED(g);
    UNUSED(v);
}
void gui_view_port_send_to_front(Gui* g, ViewPort* v) {
    UNUSED(g);
    UNUSED(v);
}
ViewPort* view_port_alloc(void) {
    return NULL;
}
void view_port_free(ViewPort* v) {
    UNUSED(v);
}
void view_port_draw_callback_set(ViewPort* v, ViewPortDrawCallback cb, void* c) {
    UNUSED(v);
    UNUSED(cb);
    UNUSED(c);
}
void view_port_input_callback_set(ViewPort* v, ViewPortInputCallback cb, void* c) {
    UNUSED(v);
    UNUSED(cb);
    UNUSED(c);
}
void view_port_update(ViewPort* v) {
    UNUSED(v);
}
void view_port_enabled_set(ViewPort* v, bool e) {
    UNUSED(v);
    UNUSED(e);
}
size_t canvas_width(const Canvas* c) {
    UNUSED(c);
    return 128;
}
void elements_string_fit_width(Canvas* c, FuriString* s, size_t w) {
    UNUSED(c);
    UNUSED(s);
    UNUSED(w);
}
void canvas_clear(Canvas* c) {
    UNUSED(c);
}
void canvas_set_font(Canvas* c, Font f) {
    UNUSED(c);
    UNUSED(f);
}
void canvas_draw_str_aligned(Canvas* c, int x, int y, Align h, Align v, const char* s) {
    UNUSED(c);
    UNUSED(x);
    UNUSED(y);
    UNUSED(h);
    UNUSED(v);
    UNUSED(s);
}
bool desktop_pin_code_is_set(void) {
    return true;
}
typedef struct Desktop Desktop;
bool desktop_api_is_locked(Desktop* d) {
    UNUSED(d);
    return false;
}
void desktop_api_unlock(Desktop* d) {
    UNUSED(d);
}

// =============
// Test helpers
// =============

// Standard NIST P-256 generator G (valid uncompressed SEC1 point)
static const uint8_t PUBKEY_1[HOST_AUTH_PUBKEY_LEN] = {
    0x04, 0x6b, 0x17, 0xd1, 0xf2, 0xe1, 0x2c, 0x42, 0x47, 0xf8, 0xbc, 0xe6, 0xe5,
    0x63, 0xa4, 0x40, 0xf2, 0x77, 0x03, 0x7d, 0x81, 0x2d, 0xeb, 0x33, 0xa0, 0xf4,
    0xa1, 0x39, 0x45, 0xd8, 0x98, 0xc2, 0x96, 0x4f, 0xe3, 0x42, 0xe2, 0xfe, 0x1a,
    0x7f, 0x9b, 0x8e, 0xe7, 0xeb, 0x4a, 0x7c, 0x0f, 0x9e, 0x16, 0x2b, 0xce, 0x33,
    0x57, 0x6b, 0x31, 0x5e, 0xce, 0xcb, 0xb6, 0x40, 0x68, 0x37, 0xbf, 0x51, 0xf5,
};

// Standard NIST P-256 point 2*G (valid uncompressed SEC1 point)
static const uint8_t PUBKEY_2[HOST_AUTH_PUBKEY_LEN] = {
    0x04, 0x7c, 0xf2, 0x7b, 0x18, 0x8d, 0x03, 0x4f, 0x7e, 0x8a, 0x52, 0x38, 0x03,
    0x04, 0xb5, 0x1a, 0xc3, 0xc0, 0x89, 0x69, 0xe2, 0x77, 0xf2, 0x1b, 0x35, 0xa6,
    0x0b, 0x48, 0xfc, 0x47, 0x66, 0x99, 0x78, 0x07, 0x77, 0x55, 0x10, 0xdb, 0x8e,
    0xd0, 0x40, 0x29, 0x3d, 0x9a, 0xc6, 0x9f, 0x74, 0x30, 0xdb, 0xba, 0x7d, 0xad,
    0xe6, 0x3c, 0xe9, 0x82, 0x29, 0x9e, 0x04, 0xb7, 0x9d, 0x22, 0x78, 0x73, 0xd1,
};

static void seed_record(const HostAuthRecord* rec) {
    uint8_t buf[HOST_AUTH_FILE_LEN];
    host_auth_record_serialize(rec, buf);
    uint8_t enc[HOST_AUTH_RECORD_LEN];
    CHECK(furi_hal_crypto_encrypt(buf, enc, HOST_AUTH_RECORD_LEN));
    memcpy(
        buf + HOST_AUTH_RECORD_LEN,
        enc + HOST_AUTH_RECORD_LEN - HOST_AUTH_MAC_LEN,
        HOST_AUTH_MAC_LEN);
    g_main_file.exists = true;
    g_main_file.len = HOST_AUTH_FILE_LEN;
    memcpy(g_main_file.data, buf, HOST_AUTH_FILE_LEN);
    g_tmp_file.exists = false;
    g_tmp_file.len = 0;
    furi_hal_rtc_set_register(FuriHalRtcRegisterHostAuthEpoch, rec->epoch);
}

int main(void) {
    host_auth_init();
    CHECK(g_last_mutex != NULL);

    // 1. Empty state: no key file
    CHECK(!host_auth_is_enrolled());
    HostAuthHostInfo hosts[HOST_AUTH_MAX_HOSTS];
    size_t count = 99;
    CHECK(host_auth_list_hosts(hosts, HOST_AUTH_MAX_HOSTS, &count) == HostAuthStatusMissing);
    CHECK(count == 0);
    CHECK(g_last_thread_stack >= 3 * 1024);
    CHECK(g_last_mutex->acquire_count == 1);
    CHECK(g_last_mutex->release_count == 1);
    CHECK(g_last_mutex->lock_depth == 0);

    // Without an SD card the key file is unreachable: a storage error, not "no keys"
    g_sd_missing = true;
    CHECK(host_auth_list_hosts(hosts, HOST_AUTH_MAX_HOSTS, &count) == HostAuthStatusStorage);
    CHECK(count == 0);
    g_sd_missing = false;

    // 2. Enroll two computers and list them
    HostAuthRecord rec;
    memset(&rec, 0, sizeof(rec));
    rec.epoch = 42;
    CHECK(host_auth_record_add(&rec, PUBKEY_1, true, "Work MacBook") == HostAuthAddOk);
    CHECK(host_auth_record_add(&rec, PUBKEY_2, false, "Home Desktop") == HostAuthAddOk);
    seed_record(&rec);

    uint8_t fp1[HOST_AUTH_FINGERPRINT_LEN];
    uint8_t fp2[HOST_AUTH_FINGERPRINT_LEN];
    host_auth_fingerprint(PUBKEY_1, fp1);
    host_auth_fingerprint(PUBKEY_2, fp2);

    CHECK(host_auth_is_enrolled());
    CHECK(host_auth_list_hosts(hosts, HOST_AUTH_MAX_HOSTS, &count) == HostAuthStatusOk);
    CHECK(count == 2);
    CHECK(strcmp(hosts[0].label, "Work MacBook") == 0);
    CHECK(memcmp(hosts[0].fp, fp1, HOST_AUTH_FINGERPRINT_LEN) == 0);
    CHECK(hosts[0].require_uv == true);
    CHECK(strcmp(hosts[1].label, "Home Desktop") == 0);
    CHECK(memcmp(hosts[1].fp, fp2, HOST_AUTH_FINGERPRINT_LEN) == 0);
    CHECK(hosts[1].require_uv == false);

    // Respects max_hosts limit
    HostAuthHostInfo one[1];
    CHECK(host_auth_list_hosts(one, 1, &count) == HostAuthStatusOk);
    CHECK(count == 1);
    CHECK(strcmp(one[0].label, "Work MacBook") == 0);

    // Save a backup copy of the 2-host file to test anti-rollback after revoke
    MemFile backup_two_hosts = g_main_file;

    // 3. Revoking NULL or unknown fingerprint does not alter state or epoch
    uint8_t unknown_fp[HOST_AUTH_FINGERPRINT_LEN] = {0};
    CHECK(host_auth_revoke_host(NULL) == HostAuthStatusNotFound);
    CHECK(host_auth_revoke_host(unknown_fp) == HostAuthStatusNotFound);
    CHECK(furi_hal_rtc_get_register(FuriHalRtcRegisterHostAuthEpoch) == 42);

    // 4. Revoke first host: second host remains and RTC epoch advances
    CHECK(host_auth_revoke_host(fp1) == HostAuthStatusOk);
    uint32_t epoch_after_one = furi_hal_rtc_get_register(FuriHalRtcRegisterHostAuthEpoch);
    CHECK(epoch_after_one != 42);
    CHECK(epoch_after_one != 0);
    CHECK(host_auth_is_enrolled());
    CHECK(host_auth_list_hosts(hosts, HOST_AUTH_MAX_HOSTS, &count) == HostAuthStatusOk);
    CHECK(count == 1);
    CHECK(strcmp(hosts[0].label, "Home Desktop") == 0);
    CHECK(memcmp(hosts[0].fp, fp2, HOST_AUTH_FINGERPRINT_LEN) == 0);
    CHECK(hosts[0].require_uv == false);

    // Restoring backup from before revocation fails with rollback
    MemFile saved_one_host = g_main_file;
    g_main_file = backup_two_hosts;
    CHECK(host_auth_list_hosts(hosts, HOST_AUTH_MAX_HOSTS, &count) == HostAuthStatusRollback);
    CHECK(count == 0);
    g_main_file = saved_one_host;

    // 5. Revoke last host: deletes files, advances epoch, hides enrolled state
    CHECK(host_auth_revoke_host(fp2) == HostAuthStatusOk);
    uint32_t epoch_after_last = furi_hal_rtc_get_register(FuriHalRtcRegisterHostAuthEpoch);
    CHECK(epoch_after_last != epoch_after_one);
    CHECK(epoch_after_last != 0);
    CHECK(!host_auth_is_enrolled());
    CHECK(host_auth_list_hosts(hosts, HOST_AUTH_MAX_HOSTS, &count) == HostAuthStatusMissing);
    CHECK(count == 0);

    // 6. Integrity error: list/revoke report Integrity, Forget All clears it
    seed_record(&rec);
    g_main_file.data[HOST_AUTH_FILE_LEN - 1] ^= 0xFF;
    CHECK(host_auth_is_enrolled());
    CHECK(host_auth_list_hosts(hosts, HOST_AUTH_MAX_HOSTS, &count) == HostAuthStatusIntegrity);
    CHECK(host_auth_revoke_host(fp1) == HostAuthStatusIntegrity);
    uint32_t epoch_before_forget = furi_hal_rtc_get_register(FuriHalRtcRegisterHostAuthEpoch);
    CHECK(host_auth_forget_all());
    CHECK(furi_hal_rtc_get_register(FuriHalRtcRegisterHostAuthEpoch) != epoch_before_forget);
    CHECK(!host_auth_is_enrolled());

    // 7. Rollback error: list reports Rollback, Forget All clears it
    seed_record(&rec);
    furi_hal_rtc_set_register(FuriHalRtcRegisterHostAuthEpoch, 999);
    CHECK(host_auth_is_enrolled());
    CHECK(host_auth_list_hosts(hosts, HOST_AUTH_MAX_HOSTS, &count) == HostAuthStatusRollback);
    CHECK(host_auth_forget_all());
    CHECK(!host_auth_is_enrolled());

    // 8. Mutex was balanced across all operations
    CHECK(g_last_mutex->acquire_count == g_last_mutex->release_count);
    CHECK(g_last_mutex->lock_depth == 0);

    printf("host_auth_manage: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
