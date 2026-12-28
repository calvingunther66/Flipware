/* Host regression test for Sub-GHz deferred plugin selection and loader fast paths.
 *
 * Compiles real production subghz_plugins.c, subghz_plugins_table.c, subghz_txrx.c,
 * lib/subghz/environment.c, and lib/subghz/registry.c against lightweight stubs
 * with ASan + UBSan.
 */

#include <furi.h>
#include <storage/storage.h>
#include <flipper_application/flipper_application.h>
#include <flipper_application/plugins/plugin_manager.h>
#include <lib/subghz/environment.h>
#include <lib/subghz/subghz_keystore_i.h>
#include <lib/subghz/registry.h>
#include <lib/subghz/subghz_protocol_registry.h>
#include <lib/subghz/receiver.h>
#include <lib/subghz/transmitter.h>
#include <lib/subghz/subghz_setting.h>
#include <lib/subghz/subghz_worker.h>
#include <lib/subghz/devices/devices.h>
#include <lib/subghz/protocols/raw.h>
#include <lib/subghz/blocks/custom_btn.h>
#include <power/power_service/power.h>

#include "subghz_plugins.h"
#include "subghz_plugins_table.h"
#include "subghz_txrx.h"

/* ---------------- Test telemetry & fake filesystem ---------------- */

#define MAX_EVENTS 64

static struct {
    size_t storage_open_count;
    size_t storage_close_count;
    size_t fap_preload_count;
    char last_fap_preload_path[128];
    size_t receiver_alloc_count;
    size_t receiver_free_count;
    size_t plugin_load_count;
    size_t plugin_unload_count;
    size_t disabled_write_count;
    size_t stat_count;
    char loaded_paths[MAX_EVENTS][128];

    bool fap_exists;
    bool dir_exists;
    bool extract_on_preload;
    const char* dir_entries[16];
    size_t dir_entry_count;
    const char* extracted_entries[16];
    size_t extracted_entry_count;

    size_t free_heap;
    size_t max_free_block;
    size_t heap_cost_per_load;

    bool disabled_file_exists;
    char disabled_file_data[512];
    size_t disabled_file_len;

    const char* missing_file_substr;
} mock;

static void mock_reset_counters(void) {
    mock.storage_open_count = 0;
    mock.storage_close_count = 0;
    mock.fap_preload_count = 0;
    mock.last_fap_preload_path[0] = '\0';
    mock.receiver_alloc_count = 0;
    mock.receiver_free_count = 0;
    mock.plugin_load_count = 0;
    mock.plugin_unload_count = 0;
    mock.disabled_write_count = 0;
    mock.stat_count = 0;
    memset(mock.loaded_paths, 0, sizeof(mock.loaded_paths));
}

static void mock_reset_all(void) {
    memset(&mock, 0, sizeof(mock));
    mock.fap_exists = true;
    mock.dir_exists = true;
    mock.free_heap = 128 * 1024;
    mock.max_free_block = 96 * 1024;
}

/* ---------------- Built-in & plugin fake protocols ---------------- */

static const SubGhzProtocol proto_raw = {.name = "RAW", .type = SubGhzProtocolTypeRAW};
static const SubGhzProtocol proto_keeloq = {.name = "KeeLoq", .type = SubGhzProtocolTypeDynamic};
/* A test puts a protocol that is built in on top into the last one */
static const SubGhzProtocol* builtin_items[] = {&proto_raw, &proto_keeloq, &proto_keeloq};
const SubGhzProtocolRegistry subghz_protocol_registry = {
    .items = builtin_items,
    .size = COUNT_OF(builtin_items),
};

static SubGhzProtocol fake_bundle_protocols[SUBGHZ_PLUGIN_BUNDLES_MAX][16];
static const SubGhzProtocol* fake_bundle_ptrs[SUBGHZ_PLUGIN_BUNDLES_MAX][16];
static SubGhzProtocolPlugin fake_bundle_eps[SUBGHZ_PLUGIN_BUNDLES_MAX];

static void init_fake_bundle_eps(void) {
    for(size_t i = 0; i < subghz_plugin_bundle_count; i++) {
        const SubGhzPluginBundle* b = &subghz_plugin_bundles[i];
        assert(b->protocol_count <= 16);
        for(size_t j = 0; j < b->protocol_count; j++) {
            fake_bundle_protocols[i][j].name = b->protocol_names[j];
            fake_bundle_protocols[i][j].type = SubGhzProtocolTypeStatic;
            fake_bundle_ptrs[i][j] = &fake_bundle_protocols[i][j];
        }
        fake_bundle_eps[i].items = fake_bundle_ptrs[i];
        fake_bundle_eps[i].count = b->protocol_count;
    }
}

static const SubGhzProtocolPlugin* find_ep_for_path(const char* path) {
    for(size_t i = 0; i < subghz_plugin_bundle_count; i++) {
        if(strstr(path, subghz_plugin_bundles[i].file) ||
           (subghz_plugin_bundles[i].file_rx && strstr(path, subghz_plugin_bundles[i].file_rx))) {
            return &fake_bundle_eps[i];
        }
    }
    return NULL;
}

/* ---------------- FuriString & Furi stubs ---------------- */

FuriString* furi_string_alloc(void) {
    FuriString* s = calloc(1, sizeof(FuriString));
    s->cap = 32;
    s->data = calloc(1, s->cap);
    return s;
}

static void furi_string_reserve(FuriString* s, size_t need) {
    if(need + 1 <= s->cap) return;
    size_t new_cap = s->cap ? s->cap * 2 : 32;
    while(new_cap < need + 1)
        new_cap *= 2;
    s->data = realloc(s->data, new_cap);
    s->cap = new_cap;
}

FuriString* furi_string_alloc_printf(const char* fmt, ...) {
    FuriString* s = furi_string_alloc();
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    furi_string_reserve(s, (size_t)n);
    va_start(ap, fmt);
    vsnprintf(s->data, s->cap, fmt, ap);
    va_end(ap);
    s->len = (size_t)n;
    return s;
}

void furi_string_free(FuriString* str) {
    if(!str) return;
    free(str->data);
    free(str);
}

void furi_string_set(FuriString* str, const char* cstr) {
    size_t n = strlen(cstr);
    furi_string_reserve(str, n);
    memcpy(str->data, cstr, n + 1);
    str->len = n;
}

void furi_string_printf(FuriString* str, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    furi_string_reserve(str, (size_t)n);
    va_start(ap, fmt);
    vsnprintf(str->data, str->cap, fmt, ap);
    va_end(ap);
    str->len = (size_t)n;
}

void furi_string_push_back(FuriString* str, char c) {
    furi_string_reserve(str, str->len + 1);
    str->data[str->len++] = c;
    str->data[str->len] = '\0';
}

size_t furi_string_size(const FuriString* str) {
    return str->len;
}

const char* furi_string_get_cstr(const FuriString* str) {
    return str->data;
}

size_t furi_string_search_str(const FuriString* str, const char* needle, size_t pos) {
    if(pos > str->len) return FURI_STRING_FAILURE;
    const char* found = strstr(str->data + pos, needle);
    return found ? (size_t)(found - str->data) : FURI_STRING_FAILURE;
}

static int dummy_storage_record;
static int dummy_power_record;

void* furi_record_open(const char* name) {
    if(strcmp(name, RECORD_STORAGE) == 0) {
        mock.storage_open_count++;
        return &dummy_storage_record;
    }
    return &dummy_power_record;
}

void furi_record_close(const char* name) {
    if(strcmp(name, RECORD_STORAGE) == 0) {
        mock.storage_close_count++;
    }
}

size_t memmgr_get_free_heap(void) {
    return mock.free_heap;
}

size_t memmgr_heap_get_max_free_block(void) {
    return mock.max_free_block;
}

const GpioPin gpio_ibutton = {0};
const GpioPin gpio_speaker = {0};
bool furi_hal_power_is_otg_enabled(void) {
    return false;
}
bool furi_hal_speaker_acquire(uint32_t timeout) {
    UNUSED(timeout);
    return false;
}
bool furi_hal_speaker_is_mine(void) {
    return false;
}
void furi_hal_speaker_release(void) {
}

/* ---------------- Storage & FlipperApplication stubs ---------------- */

struct File {
    size_t dir_idx;
    bool dir_open;
    bool open_read;
    bool open_write;
    size_t rw_pos;
};

File* storage_file_alloc(Storage* storage) {
    UNUSED(storage);
    return calloc(1, sizeof(File));
}

void storage_file_free(File* file) {
    free(file);
}

bool storage_file_open(
    File* file,
    const char* path,
    FS_AccessMode access_mode,
    FS_OpenMode open_mode) {
    UNUSED(open_mode);
    file->open_read = false;
    file->open_write = false;
    file->rw_pos = 0;
    if(strcmp(path, EXT_PATH("subghz/assets/disabled_plugins.txt")) == 0) {
        if(access_mode == FSAM_READ) {
            if(!mock.disabled_file_exists) return false;
            file->open_read = true;
            return true;
        }
        if(access_mode == FSAM_WRITE) {
            mock.disabled_write_count++;
            mock.disabled_file_exists = true;
            mock.disabled_file_len = 0;
            mock.disabled_file_data[0] = '\0';
            file->open_write = true;
            return true;
        }
    }
    return false;
}

bool storage_file_close(File* file) {
    file->open_read = false;
    file->open_write = false;
    return true;
}

size_t storage_file_read(File* file, void* buff, size_t bytes_to_read) {
    if(!file->open_read || file->rw_pos >= mock.disabled_file_len) return 0;
    size_t avail = mock.disabled_file_len - file->rw_pos;
    size_t n = bytes_to_read < avail ? bytes_to_read : avail;
    memcpy(buff, mock.disabled_file_data + file->rw_pos, n);
    file->rw_pos += n;
    return n;
}

size_t storage_file_write(File* file, const void* buff, size_t bytes_to_write) {
    if(!file->open_write) return 0;
    if(mock.disabled_file_len + bytes_to_write >= sizeof(mock.disabled_file_data)) return 0;
    memcpy(mock.disabled_file_data + mock.disabled_file_len, buff, bytes_to_write);
    mock.disabled_file_len += bytes_to_write;
    mock.disabled_file_data[mock.disabled_file_len] = '\0';
    return bytes_to_write;
}

bool storage_file_exists(Storage* storage, const char* path) {
    UNUSED(storage);
    if(strcmp(path, EXT_PATH("apps/Sub-GHz/subghz.fap")) == 0) {
        return mock.fap_exists;
    }
    if(strcmp(path, EXT_PATH("subghz/assets/disabled_plugins.txt")) == 0) {
        return mock.disabled_file_exists;
    }
    return true;
}

bool storage_simply_mkdir(Storage* storage, const char* path) {
    UNUSED(storage);
    UNUSED(path);
    return true;
}

bool storage_simply_remove(Storage* storage, const char* path) {
    UNUSED(storage);
    if(strcmp(path, EXT_PATH("subghz/assets/disabled_plugins.txt")) == 0) {
        mock.disabled_write_count++;
        mock.disabled_file_exists = false;
        mock.disabled_file_len = 0;
        mock.disabled_file_data[0] = '\0';
        return true;
    }
    return false;
}

FS_Error storage_common_stat(Storage* storage, const char* path, FileInfo* fileinfo) {
    UNUSED(storage);
    mock.stat_count++;
    if(mock.missing_file_substr && strstr(path, mock.missing_file_substr)) {
        return FSE_NOT_EXIST;
    }
    if(find_ep_for_path(path)) {
        fileinfo->size = 8 * 1024;
        return FSE_OK;
    }
    return FSE_NOT_EXIST;
}

bool storage_dir_open(File* file, const char* path) {
    if(strcmp(path, EXT_PATH("apps_assets/subghz/plugins")) != 0) return false;
    if(!mock.dir_exists) return false;
    file->dir_open = true;
    file->dir_idx = 0;
    return true;
}

bool storage_dir_read(File* file, FileInfo* fileinfo, char* name, uint16_t name_maxlen) {
    UNUSED(fileinfo);
    if(!file->dir_open || file->dir_idx >= mock.dir_entry_count) return false;
    strncpy(name, mock.dir_entries[file->dir_idx++], name_maxlen - 1);
    name[name_maxlen - 1] = '\0';
    return true;
}

bool storage_dir_close(File* file) {
    file->dir_open = false;
    return true;
}

const ElfApiInterface* const firmware_api_interface = NULL;

struct FlipperApplication {
    int dummy;
};

FlipperApplication* flipper_application_alloc(Storage* storage, const ElfApiInterface* api) {
    UNUSED(storage);
    UNUSED(api);
    return calloc(1, sizeof(FlipperApplication));
}

int flipper_application_preload(FlipperApplication* app, const char* path) {
    UNUSED(app);
    mock.fap_preload_count++;
    strncpy(mock.last_fap_preload_path, path, sizeof(mock.last_fap_preload_path) - 1);
    if(mock.extract_on_preload) {
        mock.dir_exists = true;
        mock.dir_entry_count = mock.extracted_entry_count;
        for(size_t i = 0; i < mock.extracted_entry_count; i++) {
            mock.dir_entries[i] = mock.extracted_entries[i];
        }
    }
    return 0;
}

void flipper_application_free(FlipperApplication* app) {
    free(app);
}

/* ---------------- PluginManager stubs ---------------- */

struct PluginManager {
    const SubGhzProtocolPlugin* eps[SUBGHZ_PLUGIN_BUNDLES_MAX];
    uint32_t count;
};

PluginManager* plugin_manager_alloc(
    const char* appid,
    uint32_t api_version,
    const ElfApiInterface* api_interface) {
    UNUSED(appid);
    UNUSED(api_version);
    UNUSED(api_interface);
    return calloc(1, sizeof(PluginManager));
}

void plugin_manager_free(PluginManager* manager) {
    if(!manager) return;
    mock.plugin_unload_count += manager->count;
    mock.free_heap += manager->count * mock.heap_cost_per_load;
    free(manager);
}

PluginManagerError plugin_manager_load_single(PluginManager* manager, const char* path) {
    const SubGhzProtocolPlugin* ep = find_ep_for_path(path);
    if(!ep) return PluginManagerErrorLoaderError;
    if(mock.plugin_load_count < MAX_EVENTS) {
        strncpy(mock.loaded_paths[mock.plugin_load_count], path, sizeof(mock.loaded_paths[0]) - 1);
    }
    mock.plugin_load_count++;
    if(mock.heap_cost_per_load <= mock.free_heap) {
        mock.free_heap -= mock.heap_cost_per_load;
    } else {
        mock.free_heap = 0;
    }
    manager->eps[manager->count++] = ep;
    return PluginManagerErrorNone;
}

uint32_t plugin_manager_get_count(PluginManager* manager) {
    return manager->count;
}

const void* plugin_manager_get_ep(PluginManager* manager, uint32_t index) {
    return index < manager->count ? manager->eps[index] : NULL;
}

/* ---------------- SubGhz stubs for subghz_txrx.c ---------------- */

SubGhzKeystore* subghz_keystore_alloc(void) {
    return calloc(1, sizeof(SubGhzKeystore));
}
void subghz_keystore_free(SubGhzKeystore* instance) {
    free(instance);
}
bool subghz_keystore_load(SubGhzKeystore* instance, const char* filename) {
    UNUSED(instance);
    UNUSED(filename);
    return true;
}
SubGhzKeyArray_t* subghz_keystore_get_data(SubGhzKeystore* instance) {
    UNUSED(instance);
    return NULL;
}
void subghz_keystore_reset_kl(SubGhzKeystore* instance) {
    UNUSED(instance);
}

struct FlipperFormat {
    int dummy;
};
FlipperFormat* flipper_format_string_alloc(void) {
    return calloc(1, sizeof(FlipperFormat));
}
void flipper_format_free(FlipperFormat* flipper_format) {
    free(flipper_format);
}
bool flipper_format_rewind(FlipperFormat* flipper_format) {
    UNUSED(flipper_format);
    return false;
}
bool flipper_format_read_string(FlipperFormat* flipper_format, const char* key, FuriString* data) {
    UNUSED(flipper_format);
    UNUSED(key);
    UNUSED(data);
    return false;
}

struct SubGhzWorker {
    void* context;
};
SubGhzWorker* subghz_worker_alloc(void) {
    return calloc(1, sizeof(SubGhzWorker));
}
void subghz_worker_free(SubGhzWorker* instance) {
    free(instance);
}
void subghz_worker_set_overrun_callback(SubGhzWorker* instance, SubGhzWorkerOverrunCallback cb) {
    UNUSED(instance);
    UNUSED(cb);
}
void subghz_worker_set_pair_callback(SubGhzWorker* instance, SubGhzWorkerPairCallback cb) {
    UNUSED(instance);
    UNUSED(cb);
}
void subghz_worker_set_context(SubGhzWorker* instance, void* context) {
    instance->context = context;
}
void subghz_worker_start(SubGhzWorker* instance) {
    UNUSED(instance);
}
void subghz_worker_stop(SubGhzWorker* instance) {
    UNUSED(instance);
}
bool subghz_worker_is_running(SubGhzWorker* instance) {
    UNUSED(instance);
    return false;
}
void subghz_worker_rx_callback(bool level, uint32_t duration, void* context) {
    UNUSED(level);
    UNUSED(duration);
    UNUSED(context);
}

struct SubGhzSetting {
    uint8_t dummy_preset_data[16];
};
SubGhzSetting* subghz_setting_alloc(void) {
    return calloc(1, sizeof(SubGhzSetting));
}
void subghz_setting_free(SubGhzSetting* instance) {
    free(instance);
}
void subghz_setting_load(SubGhzSetting* instance, const char* file_path) {
    UNUSED(instance);
    UNUSED(file_path);
}
uint32_t subghz_setting_get_default_frequency(SubGhzSetting* instance) {
    UNUSED(instance);
    return 433920000;
}
void subghz_setting_set_default_frequency(SubGhzSetting* instance, uint32_t frequency) {
    UNUSED(instance);
    UNUSED(frequency);
}
const char* subghz_setting_get_preset_name(SubGhzSetting* instance, size_t idx) {
    UNUSED(instance);
    if(idx == 0) return "AM650";
    if(idx == 1) return "FM476";
    return "2FSKDev238";
}
uint8_t* subghz_setting_get_preset_data(SubGhzSetting* instance, size_t idx) {
    UNUSED(idx);
    return instance->dummy_preset_data;
}
size_t subghz_setting_get_preset_data_size(SubGhzSetting* instance, size_t idx) {
    UNUSED(instance);
    UNUSED(idx);
    return sizeof(instance->dummy_preset_data);
}
uint8_t* subghz_setting_get_preset_data_by_name(SubGhzSetting* instance, const char* name) {
    UNUSED(name);
    return instance->dummy_preset_data;
}
size_t subghz_setting_get_hopper_frequency_count(SubGhzSetting* instance) {
    UNUSED(instance);
    return 1;
}
uint32_t subghz_setting_get_hopper_frequency(SubGhzSetting* instance, size_t idx) {
    UNUSED(instance);
    UNUSED(idx);
    return 433920000;
}

struct SubGhzReceiver {
    SubGhzEnvironment* env;
    SubGhzProtocolDecoderBase decoder;
};

SubGhzReceiver* subghz_receiver_alloc_init(SubGhzEnvironment* environment) {
    mock.receiver_alloc_count++;
    SubGhzReceiver* r = calloc(1, sizeof(SubGhzReceiver));
    r->env = environment;
    return r;
}
void subghz_receiver_free(SubGhzReceiver* instance) {
    assert(instance != NULL);
    mock.receiver_free_count++;
    free(instance);
}
void subghz_receiver_reset(SubGhzReceiver* instance) {
    UNUSED(instance);
}
void subghz_receiver_decode(SubGhzReceiver* instance, bool level, uint32_t duration) {
    UNUSED(instance);
    UNUSED(level);
    UNUSED(duration);
}
void subghz_receiver_set_filter(SubGhzReceiver* instance, SubGhzProtocolFlag filter) {
    assert(instance != NULL);
    UNUSED(filter);
}
void subghz_receiver_set_ignore_filter(SubGhzReceiver* instance, SubGhzProtocolFilter filter) {
    assert(instance != NULL);
    UNUSED(filter);
}
void subghz_receiver_set_rx_callback(
    SubGhzReceiver* instance,
    SubGhzReceiverCallback callback,
    void* context) {
    assert(instance != NULL);
    UNUSED(callback);
    UNUSED(context);
}
SubGhzProtocolDecoderBase*
    subghz_receiver_search_decoder_base_by_name(SubGhzReceiver* instance, const char* name) {
    assert(instance != NULL);
    const SubGhzProtocolRegistry* reg = subghz_environment_get_protocol_registry(instance->env);
    const SubGhzProtocol* p = subghz_protocol_registry_get_by_name(reg, name);
    if(!p) return NULL;
    instance->decoder.protocol = p;
    return &instance->decoder;
}

SubGhzTransmitter*
    subghz_transmitter_alloc_init(SubGhzEnvironment* environment, const char* name) {
    UNUSED(environment);
    UNUSED(name);
    return NULL;
}
void subghz_transmitter_free(SubGhzTransmitter* instance) {
    UNUSED(instance);
}
SubGhzProtocolStatus
    subghz_transmitter_deserialize(SubGhzTransmitter* instance, FlipperFormat* flipper_format) {
    UNUSED(instance);
    UNUSED(flipper_format);
    return SubGhzProtocolStatusError;
}
void subghz_transmitter_stop(SubGhzTransmitter* instance) {
    UNUSED(instance);
}
void* subghz_transmitter_get_protocol_instance(SubGhzTransmitter* instance) {
    UNUSED(instance);
    return NULL;
}
int32_t subghz_transmitter_yield(void* context) {
    UNUSED(context);
    return 0;
}
void subghz_protocol_raw_file_encoder_worker_set_callback_end(
    SubGhzProtocolEncoderRAW* instance,
    SubGhzProtocolEncoderRAWCallbackEnd callback,
    void* context) {
    UNUSED(instance);
    UNUSED(callback);
    UNUSED(context);
}

static struct SubGhzDevice {
    const char* name;
} int_device = {.name = SUBGHZ_DEVICE_CC1101_INT_NAME};

void subghz_devices_init(void) {
}
void subghz_devices_deinit(void) {
}
const SubGhzDevice* subghz_devices_get_by_name(const char* name) {
    if(strcmp(name, SUBGHZ_DEVICE_CC1101_INT_NAME) == 0) return &int_device;
    return NULL;
}
const char* subghz_devices_get_name(const SubGhzDevice* device) {
    return device->name;
}
bool subghz_devices_is_connect(const SubGhzDevice* device) {
    UNUSED(device);
    return false;
}
void subghz_devices_begin(const SubGhzDevice* device) {
    UNUSED(device);
}
void subghz_devices_end(const SubGhzDevice* device) {
    UNUSED(device);
}
void subghz_devices_reset(const SubGhzDevice* device) {
    UNUSED(device);
}
void subghz_devices_idle(const SubGhzDevice* device) {
    UNUSED(device);
}
void subghz_devices_sleep(const SubGhzDevice* device) {
    UNUSED(device);
}
void subghz_devices_load_preset(
    const SubGhzDevice* device,
    FuriHalSubGhzPreset preset,
    uint8_t* preset_data) {
    UNUSED(device);
    UNUSED(preset);
    UNUSED(preset_data);
}
uint32_t subghz_devices_set_frequency(const SubGhzDevice* device, uint32_t frequency) {
    UNUSED(device);
    return frequency;
}
void subghz_devices_flush_rx(const SubGhzDevice* device) {
    UNUSED(device);
}
bool subghz_devices_set_tx(const SubGhzDevice* device) {
    UNUSED(device);
    return true;
}
void subghz_devices_start_async_rx(const SubGhzDevice* device, void* cb, void* ctx) {
    UNUSED(device);
    UNUSED(cb);
    UNUSED(ctx);
}
void subghz_devices_stop_async_rx(const SubGhzDevice* device) {
    UNUSED(device);
}
bool subghz_devices_start_async_tx(const SubGhzDevice* device, void* cb, void* ctx) {
    UNUSED(device);
    UNUSED(cb);
    UNUSED(ctx);
    return true;
}
void subghz_devices_stop_async_tx(const SubGhzDevice* device) {
    UNUSED(device);
}
void subghz_devices_set_async_mirror_pin(const SubGhzDevice* device, const GpioPin* pin) {
    UNUSED(device);
    UNUSED(pin);
}
float subghz_devices_get_rssi(const SubGhzDevice* device) {
    UNUSED(device);
    return -90.0f;
}
bool subghz_devices_is_frequency_valid(const SubGhzDevice* device, uint32_t frequency) {
    UNUSED(device);
    UNUSED(frequency);
    return true;
}
SubGhzTx subghz_devices_check_tx(const SubGhzDevice* device, uint32_t frequency) {
    UNUSED(device);
    UNUSED(frequency);
    return SubGhzTxAllowed;
}
void subghz_custom_btns_reset(void) {
}
void faac_slh_reset_prog_mode(void) {
}
void power_enable_otg(Power* power, bool enable) {
    UNUSED(power);
    UNUSED(enable);
}

/* ---------------- Regression Tests ---------------- */

static void test_fm_startup_avoids_am_preload_and_allocs_receiver_once(void) {
    mock_reset_all();
    SubGhzTxRx* txrx = subghz_txrx_alloc();

    /* Deferred: subghz_txrx_alloc() must not load any plugins or allocate receiver eagerly. */
    assert(mock.plugin_load_count == 0);
    assert(mock.receiver_alloc_count == 0);

    mock_reset_counters();

    /* Simulate subghz_alloc(false) after loading custom presets + last_settings with FM476. */
    subghz_txrx_set_preset_internal(txrx, 433920000, 1 /* FM476 */, 0);
    subghz_txrx_plugins_load(txrx);

    /* Only the 4 FM bundles loaded, 0 AM-only bundles, 1 RECORD_STORAGE open, 1 receiver alloc. */
    assert(mock.plugin_load_count == 4);
    assert(mock.plugin_unload_count == 0);
    assert(mock.receiver_alloc_count == 1);
    assert(mock.receiver_free_count == 0);
    assert(mock.storage_open_count == 1);
    assert(mock.storage_close_count == 1);

    for(size_t i = 0; i < mock.plugin_load_count; i++) {
        bool is_fm =
            strstr(mock.loaded_paths[i], "ht12x") || strstr(mock.loaded_paths[i], "ansonic") ||
            strstr(mock.loaded_paths[i], "pager") || strstr(mock.loaded_paths[i], "bisecur");
        assert(is_fm);
    }

    /* Switching to AM afterwards opens RECORD_STORAGE once for the entire 10-bundle AM batch. */
    mock_reset_counters();
    subghz_txrx_set_preset_internal(txrx, 433920000, 0 /* AM650 */, 0);
    assert(mock.plugin_load_count == 0); /* a preset alone loads nothing, receiving does */
    subghz_txrx_plugins_load(txrx);
    assert(mock.plugin_unload_count == 3); /* ansonic, pager, bisecur unloaded; ht12x kept */
    assert(mock.plugin_load_count == 10); /* 10 AM-only bundles loaded */
    assert(mock.storage_open_count == 1);
    assert(mock.storage_close_count == 1);
    assert(mock.receiver_free_count == 1);
    assert(mock.receiver_alloc_count == 1);

    subghz_txrx_free(txrx);
}

static void test_tx_only_builtin_and_plugin_on_demand(void) {
    /* 1. TX-only launch for RAW / built-in KeeLoq triggers 0 .fal loads. */
    mock_reset_all();
    SubGhzTxRx* txrx = subghz_txrx_alloc();
    subghz_txrx_receiver_set_filter(txrx, SubGhzProtocolFlag_Decodable);
    subghz_txrx_receiver_set_ignore_filter(txrx, 0);
    assert(mock.plugin_load_count == 0);
    assert(mock.receiver_alloc_count == 0);

    /* subghz_key_load() sets preset without triggering preset bundle preload in TX-only mode. */
    subghz_txrx_set_preset(txrx, "AM650", 433920000, NAN, NAN, NULL, 0);
    assert(mock.plugin_load_count == 0);
    assert(mock.receiver_alloc_count == 0);

    assert(subghz_txrx_load_decoder_by_name_protocol(txrx, "RAW"));
    assert(mock.plugin_load_count == 0);
    assert(mock.receiver_alloc_count == 1);

    assert(subghz_txrx_load_decoder_by_name_protocol(txrx, "KeeLoq"));
    assert(mock.plugin_load_count == 0);
    assert(mock.receiver_alloc_count == 1);
    subghz_txrx_free(txrx);

    /* 2. TX-only launch for a plugin protocol (Princeton) loads only its single bundle and allocs receiver once. */
    mock_reset_all();
    txrx = subghz_txrx_alloc();
    subghz_txrx_set_preset(txrx, "AM650", 433920000, NAN, NAN, NULL, 0);
    assert(mock.plugin_load_count == 0);
    assert(mock.receiver_alloc_count == 0);

    assert(subghz_txrx_load_decoder_by_name_protocol(txrx, "Princeton"));
    assert(mock.plugin_load_count == 1);
    assert(strstr(mock.loaded_paths[0], "subghz_plugin_remotes1.fal") != NULL);
    assert(mock.receiver_alloc_count == 1);
    subghz_txrx_free(txrx);
}

static size_t find_bundle_index(const char* id);

/* Receiving loads the bundles without encoders where there is such a file, and for a band with
 * little memory the bundles of that band come first. */
static void test_receive_only_files_and_band_order(void) {
    mock_reset_all();
    SubGhzTxRx* txrx = subghz_txrx_alloc();
    subghz_txrx_set_preset_internal(txrx, 433920000, 0 /* AM650 */, 0);
    subghz_txrx_plugins_load(txrx);
    assert(mock.plugin_load_count == 11);
    size_t receive_only = 0;
    for(size_t i = 0; i < mock.plugin_load_count; i++) {
        if(strstr(mock.loaded_paths[i], "remotes")) {
            assert(strstr(mock.loaded_paths[i], "_rx.fal"));
            receive_only++;
        }
    }
    assert(receive_only == 5);

    /* Showing a captured signal needs nothing more, a protocol of a loaded bundle is there. */
    mock_reset_counters();
    assert(subghz_txrx_load_decoder_by_name_protocol(txrx, "CAME"));
    assert(mock.plugin_load_count == 0);

    /* Everything fits, so another band has nothing to load and keeps the receiver. */
    subghz_txrx_set_preset_internal(txrx, 315000000, 0 /* AM650 */, 0);
    subghz_txrx_plugins_load(txrx);
    assert(mock.plugin_load_count == 0);
    assert(mock.receiver_free_count == 0);

    /* Unloading gives everything back, and receiving is what loads it again. */
    subghz_txrx_plugins_unload(txrx);
    assert(subghz_txrx_plugins_get_loaded_count(txrx) == 0);
    assert(mock.plugin_unload_count == 11);
    subghz_txrx_rx_start(txrx);
    subghz_txrx_stop(txrx);
    assert(subghz_txrx_plugins_get_loaded_count(txrx) == 0); /* Read RAW decodes nothing */
    subghz_txrx_free(txrx);

    /* Memory for two bundles: remotes1 and the one for the band. */
    mock_reset_all();
    mock.free_heap = 48 * 1024;
    mock.max_free_block = 48 * 1024;
    mock.heap_cost_per_load = 8 * 1024;
    txrx = subghz_txrx_alloc();
    size_t idx_r1 = find_bundle_index("remotes1");
    size_t idx_r2 = find_bundle_index("remotes2");
    size_t idx_r3 = find_bundle_index("remotes3");
    subghz_txrx_set_preset_internal(txrx, 433920000, 0 /* AM650 */, 0);
    subghz_txrx_plugins_load(txrx);
    assert(subghz_txrx_plugins_get_bundle_status(txrx, idx_r1) == SubGhzPluginStatusLoaded);
    assert(subghz_txrx_plugins_get_bundle_status(txrx, idx_r2) == SubGhzPluginStatusLoaded);
    assert(subghz_txrx_plugins_get_bundle_status(txrx, idx_r3) == SubGhzPluginStatusLowHeap);
    subghz_txrx_set_preset_internal(txrx, 315000000, 0 /* AM650 */, 0);
    subghz_txrx_plugins_load(txrx);
    assert(subghz_txrx_plugins_get_bundle_status(txrx, idx_r1) == SubGhzPluginStatusLoaded);
    assert(subghz_txrx_plugins_get_bundle_status(txrx, idx_r2) == SubGhzPluginStatusLowHeap);
    assert(subghz_txrx_plugins_get_bundle_status(txrx, idx_r3) == SubGhzPluginStatusLoaded);

    /* A signal from before of a bundle that is gone: the others make room for it, with its
     * encoders, until the next time receiving is set up. */
    mock_reset_counters();
    assert(subghz_txrx_load_decoder_by_name_protocol(txrx, "BETT"));
    assert(subghz_txrx_plugins_get_bundle_status(txrx, idx_r2) == SubGhzPluginStatusLoaded);
    assert(strstr(mock.loaded_paths[mock.plugin_load_count - 1], "remotes2.fal"));
    subghz_txrx_plugins_load(txrx);
    assert(subghz_txrx_plugins_get_bundle_status(txrx, idx_r2) == SubGhzPluginStatusLowHeap);
    assert(subghz_txrx_plugins_get_bundle_status(txrx, idx_r3) == SubGhzPluginStatusLoaded);
    subghz_txrx_free(txrx);
}

/* Protocols that the firmware has itself are not loaded a second time. */
static void test_built_in_bundles_are_not_loaded(void) {
    mock_reset_all();
    static const SubGhzProtocol princeton = {
        .name = "Princeton", .type = SubGhzProtocolTypeStatic};
    builtin_items[2] = &princeton;

    SubGhzTxRx* txrx = subghz_txrx_alloc();
    subghz_txrx_set_preset_internal(txrx, 433920000, 0 /* AM650 */, 0);
    subghz_txrx_plugins_load(txrx);
    assert(mock.plugin_load_count == 10);
    for(size_t i = 0; i < mock.plugin_load_count; i++) {
        assert(!strstr(mock.loaded_paths[i], "remotes1"));
    }
    assert(subghz_txrx_plugins_get_bundle_status(txrx, 0) == SubGhzPluginStatusLoaded);
    mock_reset_counters();
    assert(subghz_txrx_load_decoder_by_name_protocol(txrx, "Princeton"));
    assert(mock.plugin_load_count == 0);
    subghz_txrx_free(txrx);

    mock_reset_all();
    mock.dir_entries[0] = "subghz_plugin_remotes1.fal";
    mock.dir_entries[1] = "subghz_plugin_ws1.fal";
    mock.dir_entry_count = 2;
    SubGhzEnvironment* env = subghz_environment_alloc();
    assert(subghz_environment_load_plugins(env));
    assert(mock.plugin_load_count == 0);
    assert(subghz_environment_get_protocol_registry(env) == &subghz_protocol_registry);
    subghz_environment_free(env);

    builtin_items[2] = &proto_keeloq;
}

static bool registry_has(SubGhzPlugins* plugins, const char* name) {
    return subghz_protocol_registry_get_by_name(subghz_plugins_get_registry(plugins), name) !=
           NULL;
}

/* They still follow the modulation and the Protocol Plugins switches, without the SD card or
 * a limit on memory. */
static void test_built_in_bundles_follow_the_settings(void) {
    mock_reset_all();
    mock.free_heap = 4 * 1024;
    mock.max_free_block = 4 * 1024;
    static const SubGhzProtocol princeton = {
        .name = "Princeton", .type = SubGhzProtocolTypeStatic};
    static const SubGhzProtocol pocsag = {.name = "POCSAG", .type = SubGhzProtocolTypeStatic};
    static const SubGhzProtocol* items[] = {&pocsag, &princeton, &proto_raw};
    static const SubGhzProtocolRegistry base = {.items = items, .size = COUNT_OF(items)};
    SubGhzPlugins* plugins = subghz_plugins_alloc(&base);
    size_t remotes1 = SIZE_MAX;
    size_t pager = SIZE_MAX;
    for(size_t i = 0; i < subghz_plugins_bundle_count(); i++) {
        if(strcmp(subghz_plugins_get_bundle_id(i), "remotes1") == 0) remotes1 = i;
        if(strcmp(subghz_plugins_get_bundle_id(i), "pager") == 0) pager = i;
    }
    assert(remotes1 != SIZE_MAX && pager != SIZE_MAX);

    assert(registry_has(plugins, "RAW"));
    assert(!registry_has(plugins, "Princeton") && !registry_has(plugins, "POCSAG"));

    assert(subghz_plugins_select(plugins, SubGhzPluginsModulationAM, 433920000));
    assert(registry_has(plugins, "RAW"));
    assert(registry_has(plugins, "Princeton") && !registry_has(plugins, "POCSAG"));
    assert(subghz_plugins_get_bundle_status(plugins, remotes1) == SubGhzPluginStatusLoaded);
    assert(subghz_plugins_get_bundle_status(plugins, pager) == SubGhzPluginStatusIdle);
    /* It has its encoders already */
    assert(!subghz_plugins_protocol_needs_load(plugins, "Princeton", true));
    assert(!subghz_plugins_select(plugins, SubGhzPluginsModulationAM, 433920000));

    assert(subghz_plugins_select(plugins, SubGhzPluginsModulationFM, 433920000));
    assert(!registry_has(plugins, "Princeton") && registry_has(plugins, "POCSAG"));

    /* Switched off, but a file still opens */
    subghz_plugins_set_bundle_disabled(plugins, remotes1, true);
    subghz_plugins_apply_disabled_changes(plugins, UINT32_C(1) << remotes1);
    subghz_plugins_select(plugins, SubGhzPluginsModulationAM, 433920000);
    assert(!registry_has(plugins, "Princeton"));
    assert(subghz_plugins_get_bundle_status(plugins, remotes1) == SubGhzPluginStatusDisabled);
    assert(subghz_plugins_ensure_protocol(plugins, "Princeton", true));
    assert(registry_has(plugins, "Princeton"));
    subghz_plugins_unpin(plugins);
    subghz_plugins_select(plugins, SubGhzPluginsModulationAM, 433920000);
    assert(!registry_has(plugins, "Princeton"));

    assert(mock.plugin_load_count == 0);
    subghz_plugins_free(plugins);
}

static void test_environment_load_plugins_populated_skips_fap_preload(void) {
    mock_reset_all();
    mock.dir_exists = true;
    mock.dir_entries[0] = "subghz_plugin_ws1.fal";
    mock.dir_entries[1] = "readme.txt";
    mock.dir_entries[2] = "subghz_plugin_remotes1.fal";
    mock.dir_entries[3] = "subghz_plugin_remotes1_rx.fal"; /* the app's receive-only build */
    mock.dir_entries[4] = "subghz_scenes.fal"; /* not a protocol bundle */
    mock.dir_entry_count = 5;

    SubGhzEnvironment* env = subghz_environment_alloc();
    assert(subghz_environment_load_plugins(env));

    /* Populated directory must skip flipper_application_preload() on subghz.fap. */
    assert(mock.fap_preload_count == 0);
    assert(mock.plugin_load_count == 2);
    /* Lexicographical order preserved: remotes1 before ws1. */
    assert(strstr(mock.loaded_paths[0], "subghz_plugin_remotes1.fal") != NULL);
    assert(strstr(mock.loaded_paths[1], "subghz_plugin_ws1.fal") != NULL);
    assert(mock.storage_open_count == 1);
    assert(mock.storage_close_count == 1);

    const SubGhzProtocolRegistry* reg = subghz_environment_get_protocol_registry(env);
    assert(subghz_protocol_registry_get_by_name(reg, "RAW") != NULL);
    assert(subghz_protocol_registry_get_by_name(reg, "Princeton") != NULL);

    subghz_environment_unload_plugins(env);
    assert(subghz_environment_get_protocol_registry(env) == &subghz_protocol_registry);
    subghz_environment_free(env);
}

static void test_environment_load_plugins_missing_or_empty_dir_extracts_assets(void) {
    /* Case A: missing directory triggers subghz.fap preload once and loads extracted .fal files. */
    mock_reset_all();
    mock.dir_exists = false;
    mock.fap_exists = true;
    mock.extract_on_preload = true;
    mock.extracted_entries[0] = "subghz_plugin_remotes1.fal";
    mock.extracted_entry_count = 1;

    SubGhzEnvironment* env = subghz_environment_alloc();
    assert(subghz_environment_load_plugins(env));
    assert(mock.fap_preload_count == 1);
    assert(strcmp(mock.last_fap_preload_path, EXT_PATH("apps/Sub-GHz/subghz.fap")) == 0);
    assert(mock.plugin_load_count == 1);
    subghz_environment_free(env);

    /* Case B: existing directory with zero .fal files also triggers extraction once. */
    mock_reset_all();
    mock.dir_exists = true;
    mock.dir_entries[0] = "not_a_plugin.txt";
    mock.dir_entry_count = 1;
    mock.fap_exists = true;
    mock.extract_on_preload = true;
    mock.extracted_entries[0] = "subghz_plugin_ansonic.fal";
    mock.extracted_entry_count = 1;

    env = subghz_environment_alloc();
    assert(subghz_environment_load_plugins(env));
    assert(mock.fap_preload_count == 1);
    assert(mock.plugin_load_count == 1);
    subghz_environment_free(env);

    /* Case C: missing directory and missing subghz.fap returns false cleanly. */
    mock_reset_all();
    mock.dir_exists = false;
    mock.fap_exists = false;

    env = subghz_environment_alloc();
    assert(!subghz_environment_load_plugins(env));
    assert(mock.fap_preload_count == 0);
    assert(mock.plugin_load_count == 0);
    assert(subghz_environment_get_protocol_registry(env) == &subghz_protocol_registry);
    subghz_environment_free(env);
}

static size_t find_bundle_index(const char* id) {
    for(size_t i = 0; i < subghz_plugins_bundle_count(); i++) {
        if(strcmp(subghz_plugins_get_bundle_id(i), id) == 0) return i;
    }
    assert(false && "bundle id not found");
    return 0;
}

static void test_plugin_skip_reasons_and_disabled_persistence(void) {
    mock_reset_all();
    mock.missing_file_substr = "subghz_plugin_tpms.fal";

    SubGhzTxRx* txrx = subghz_txrx_alloc();
    subghz_txrx_set_preset_internal(txrx, 433920000, 0 /* AM650 */, 0);
    subghz_txrx_plugins_load(txrx);

    size_t idx_tpms = find_bundle_index("tpms");
    size_t idx_ws1 = find_bundle_index("ws1");
    size_t idx_ansonic = find_bundle_index("ansonic");

    /* tpms is missing -> runtime skip count == 1, status == Missing. */
    assert(subghz_txrx_plugins_get_skipped_count(txrx) == 1);
    assert(subghz_txrx_plugins_get_bundle_status(txrx, idx_tpms) == SubGhzPluginStatusMissing);
    assert(subghz_txrx_plugins_get_bundle_status(txrx, idx_ws1) == SubGhzPluginStatusLoaded);
    assert(subghz_txrx_plugins_get_bundle_status(txrx, idx_ansonic) == SubGhzPluginStatusIdle);

    /* Disabling ws1 unloads it, persists disabled_plugins.txt, and does NOT increment skipped_count. */
    assert(subghz_txrx_plugins_set_bundle_disabled(txrx, idx_ws1, true));
    assert(mock.disabled_file_exists);
    assert(strstr(mock.disabled_file_data, "ws1\n") != NULL);
    assert(subghz_txrx_plugins_is_bundle_disabled(txrx, idx_ws1));
    assert(subghz_txrx_plugins_get_bundle_status(txrx, idx_ws1) == SubGhzPluginStatusDisabled);
    assert(subghz_txrx_plugins_get_skipped_count(txrx) == 1); /* still only tpms */

    /* Opening a saved .sub file for a disabled bundle (ws1 -> Nexus-TH) still loads & pins it on demand
     * without changing the disabled list. */
    assert(subghz_txrx_load_decoder_by_name_protocol(txrx, "Nexus-TH"));
    assert(subghz_txrx_plugins_is_bundle_disabled(txrx, idx_ws1));
    assert(subghz_txrx_plugins_get_bundle_status(txrx, idx_ws1) == SubGhzPluginStatusLoaded);
    assert(strstr(mock.disabled_file_data, "ws1\n") != NULL);

    /* Restarting SubGhzTxRx reads disabled_plugins.txt and skips ws1 without warning. */
    subghz_txrx_free(txrx);
    mock.missing_file_substr = NULL;
    txrx = subghz_txrx_alloc();
    subghz_txrx_set_preset_internal(txrx, 433920000, 0 /* AM650 */, 0);
    subghz_txrx_plugins_load(txrx);

    assert(subghz_txrx_plugins_is_bundle_disabled(txrx, idx_ws1));
    assert(subghz_txrx_plugins_get_bundle_status(txrx, idx_ws1) == SubGhzPluginStatusDisabled);
    assert(subghz_txrx_plugins_get_skipped_count(txrx) == 0);

    /* Re-enabling the last disabled bundle deletes disabled_plugins.txt and reloads ws1. */
    assert(subghz_txrx_plugins_set_bundle_disabled(txrx, idx_ws1, false));
    assert(!mock.disabled_file_exists);
    assert(!subghz_txrx_plugins_is_bundle_disabled(txrx, idx_ws1));
    assert(subghz_txrx_plugins_get_bundle_status(txrx, idx_ws1) == SubGhzPluginStatusLoaded);
    assert(subghz_txrx_plugins_get_skipped_count(txrx) == 0);

    subghz_txrx_free(txrx);
}

static void test_plugin_low_heap_recovery_and_busy_rx_deferral(void) {
    mock_reset_all();
    /* 11 AM bundles exist; each costs 8 KiB in this mock. With 48 KiB free and 28 KiB reserve
     * (+ 4 KiB pre-check for 8 KiB file), only 2 bundles can fit (48 -> 40 -> 32; 32 >= 32 fails on 3rd after load or precheck). */
    mock.free_heap = 48 * 1024;
    mock.max_free_block = 48 * 1024;
    mock.heap_cost_per_load = 8 * 1024;

    SubGhzTxRx* txrx = subghz_txrx_alloc();
    subghz_txrx_set_preset_internal(txrx, 433920000, 0 /* AM650 */, 0);
    subghz_txrx_plugins_load(txrx);

    size_t idx_r1 = find_bundle_index("remotes1");
    size_t idx_next = find_bundle_index("ht12x"); /* next one for 433 MHz */
    assert(subghz_txrx_plugins_get_loaded_count(txrx) == 2);
    assert(subghz_txrx_plugins_get_skipped_count(txrx) == 9);
    assert(subghz_txrx_plugins_get_bundle_status(txrx, idx_r1) == SubGhzPluginStatusLoaded);
    assert(subghz_txrx_plugins_get_bundle_status(txrx, idx_next) == SubGhzPluginStatusLowHeap);

    /* Disabling remotes1 frees 8 KiB so the next bundle can load immediately. */
    assert(subghz_txrx_plugins_set_bundle_disabled(txrx, idx_r1, true));
    assert(subghz_txrx_plugins_get_bundle_status(txrx, idx_r1) == SubGhzPluginStatusDisabled);
    assert(subghz_txrx_plugins_get_bundle_status(txrx, idx_next) == SubGhzPluginStatusLoaded);
    assert(subghz_txrx_plugins_get_skipped_count(txrx) == 8);

    /* While RX is active, reload is deferred safely until next subghz_txrx_rx_start(). */
    size_t idx_r2 = find_bundle_index("remotes2");
    subghz_txrx_rx_start(txrx);
    mock_reset_counters();
    assert(subghz_txrx_plugins_set_bundle_disabled(txrx, idx_r2, true));
    assert(subghz_txrx_plugins_set_bundle_disabled(txrx, idx_r1, false));
    assert(mock.receiver_free_count == 0);
    assert(mock.receiver_alloc_count == 0);

    /* Next rx_start stops RX and applies the deferred reload: remotes2 unloads, remotes1 loads. */
    subghz_txrx_rx_start(txrx);
    assert(mock.receiver_free_count == 1);
    assert(mock.receiver_alloc_count == 1);
    assert(subghz_txrx_plugins_get_bundle_status(txrx, idx_r2) == SubGhzPluginStatusDisabled);
    assert(subghz_txrx_plugins_get_bundle_status(txrx, idx_r1) == SubGhzPluginStatusLoaded);

    subghz_txrx_stop(txrx);
    subghz_txrx_free(txrx);
}

static void test_deferred_toggle_commit_batches_sd_writes_and_reloads(void) {
    mock_reset_all();
    SubGhzTxRx* txrx = subghz_txrx_alloc();
    subghz_txrx_set_preset_internal(txrx, 433920000, 0 /* AM650 */, 0);
    subghz_txrx_plugins_load(txrx);

    size_t idx_ws1 = find_bundle_index("ws1");
    size_t idx_ws2 = find_bundle_index("ws2");
    size_t idx_ws3 = find_bundle_index("ws3");
    size_t idx_pager = find_bundle_index("pager");
    size_t idx_bisecur = find_bundle_index("bisecur");
    size_t idx_r1 = find_bundle_index("remotes1");

    assert(subghz_txrx_plugins_get_loaded_count(txrx) == 11);
    assert(subghz_txrx_plugins_get_skipped_count(txrx) == 0);

    /* 1. Toggling 3 active-modulation bundles performs 0 SD writes, 0 stats, 0 receiver rebuilds
     * until commit; commit performs 1 SD write and 1 receiver rebuild. */
    uint32_t initial_mask = subghz_txrx_plugins_get_disabled_mask(txrx);
    mock_reset_counters();
    subghz_txrx_plugins_set_bundle_disabled_deferred(txrx, idx_ws1, true);
    subghz_txrx_plugins_set_bundle_disabled_deferred(txrx, idx_ws2, true);
    subghz_txrx_plugins_set_bundle_disabled_deferred(txrx, idx_ws3, true);

    assert(mock.disabled_write_count == 0);
    assert(mock.storage_open_count == 0);
    assert(mock.stat_count == 0);
    assert(mock.receiver_free_count == 0);
    assert(mock.receiver_alloc_count == 0);
    assert(mock.plugin_unload_count == 0);
    assert(subghz_txrx_plugins_is_bundle_disabled(txrx, idx_ws1));
    assert(subghz_txrx_plugins_is_bundle_disabled(txrx, idx_ws2));
    assert(subghz_txrx_plugins_is_bundle_disabled(txrx, idx_ws3));

    assert(subghz_txrx_plugins_commit_disabled(txrx, initial_mask));
    assert(mock.disabled_write_count == 1);
    assert(mock.receiver_free_count == 1);
    assert(mock.receiver_alloc_count == 1);
    assert(mock.plugin_unload_count == 3);
    assert(mock.plugin_load_count == 0);
    assert(mock.stat_count == 0);
    assert(subghz_txrx_plugins_get_loaded_count(txrx) == 8);
    assert(subghz_txrx_plugins_get_skipped_count(txrx) == 0);
    assert(strstr(mock.disabled_file_data, "ws1\n") != NULL);
    assert(strstr(mock.disabled_file_data, "ws2\n") != NULL);
    assert(strstr(mock.disabled_file_data, "ws3\n") != NULL);

    /* 2. Toggling only inactive-modulation bundles (FM on AM preset) writes disabled_plugins.txt
     * once and performs 0 receiver rebuilds, 0 stats, and 0 ELF loads. */
    initial_mask = subghz_txrx_plugins_get_disabled_mask(txrx);
    mock_reset_counters();
    subghz_txrx_plugins_set_bundle_disabled_deferred(txrx, idx_pager, true);
    subghz_txrx_plugins_set_bundle_disabled_deferred(txrx, idx_bisecur, true);
    assert(mock.disabled_write_count == 0);
    assert(mock.receiver_free_count == 0);

    assert(subghz_txrx_plugins_commit_disabled(txrx, initial_mask));
    assert(mock.disabled_write_count == 1);
    assert(mock.receiver_free_count == 0);
    assert(mock.receiver_alloc_count == 0);
    assert(mock.stat_count == 0);
    assert(mock.plugin_load_count == 0);
    assert(mock.plugin_unload_count == 0);
    assert(strstr(mock.disabled_file_data, "pager\n") != NULL);
    assert(strstr(mock.disabled_file_data, "bisecur\n") != NULL);

    /* 3. Reverting all toggles before commit performs 0 SD writes and 0 receiver rebuilds. */
    initial_mask = subghz_txrx_plugins_get_disabled_mask(txrx);
    mock_reset_counters();
    subghz_txrx_plugins_set_bundle_disabled_deferred(txrx, idx_r1, true);
    subghz_txrx_plugins_set_bundle_disabled_deferred(txrx, idx_r1, false);
    assert(subghz_txrx_plugins_commit_disabled(txrx, initial_mask));
    assert(mock.disabled_write_count == 0);
    assert(mock.storage_open_count == 0);
    assert(mock.receiver_free_count == 0);
    assert(mock.receiver_alloc_count == 0);
    assert(mock.stat_count == 0);
    assert(subghz_txrx_plugins_get_bundle_status(txrx, idx_r1) == SubGhzPluginStatusLoaded);

    /* 4. On-demand load still works for a disabled inactive-modulation bundle (pager -> POCSAG). */
    assert(subghz_txrx_load_decoder_by_name_protocol(txrx, "POCSAG"));
    assert(subghz_txrx_plugins_is_bundle_disabled(txrx, idx_pager));
    assert(subghz_txrx_plugins_get_bundle_status(txrx, idx_pager) == SubGhzPluginStatusLoaded);

    subghz_txrx_free(txrx);
}

static void test_select_avoids_reprobing_missing_and_low_ram_bundles(void) {
    /* Part A: Missing bundle is not re-probed until disabled and re-enabled. */
    mock_reset_all();
    mock.missing_file_substr = "subghz_plugin_tpms.fal";

    SubGhzTxRx* txrx = subghz_txrx_alloc();
    subghz_txrx_set_preset_internal(txrx, 433920000, 0 /* AM650 */, 0);
    subghz_txrx_plugins_load(txrx);

    size_t idx_tpms = find_bundle_index("tpms");
    size_t idx_ws1 = find_bundle_index("ws1");
    assert(subghz_txrx_plugins_get_loaded_count(txrx) == 10);
    assert(subghz_txrx_plugins_get_skipped_count(txrx) == 1);
    assert(subghz_txrx_plugins_get_bundle_status(txrx, idx_tpms) == SubGhzPluginStatusMissing);

    /* Disabling ws1 unloads ws1 without re-probing Missing tpms. */
    uint32_t initial_mask = subghz_txrx_plugins_get_disabled_mask(txrx);
    mock_reset_counters();
    subghz_txrx_plugins_set_bundle_disabled_deferred(txrx, idx_ws1, true);
    assert(subghz_txrx_plugins_commit_disabled(txrx, initial_mask));
    assert(mock.stat_count == 0);
    assert(mock.plugin_unload_count == 1);
    assert(mock.plugin_load_count == 0);
    assert(subghz_txrx_plugins_get_loaded_count(txrx) == 9);
    assert(subghz_txrx_plugins_get_skipped_count(txrx) == 1);
    assert(subghz_txrx_plugins_get_bundle_status(txrx, idx_tpms) == SubGhzPluginStatusMissing);

    /* Re-enabling ws1 probes only ws1 (1 stat), not Missing tpms. */
    initial_mask = subghz_txrx_plugins_get_disabled_mask(txrx);
    mock_reset_counters();
    subghz_txrx_plugins_set_bundle_disabled_deferred(txrx, idx_ws1, false);
    assert(subghz_txrx_plugins_commit_disabled(txrx, initial_mask));
    assert(mock.stat_count == 1);
    assert(mock.plugin_load_count == 1);
    assert(subghz_txrx_plugins_get_loaded_count(txrx) == 10);
    assert(subghz_txrx_plugins_get_skipped_count(txrx) == 1);

    /* Disabling and re-enabling tpms clears its Missing skip cache and re-probes it. */
    initial_mask = subghz_txrx_plugins_get_disabled_mask(txrx);
    subghz_txrx_plugins_set_bundle_disabled_deferred(txrx, idx_tpms, true);
    assert(subghz_txrx_plugins_commit_disabled(txrx, initial_mask));
    assert(subghz_txrx_plugins_get_skipped_count(txrx) == 0);

    mock.missing_file_substr = NULL;
    initial_mask = subghz_txrx_plugins_get_disabled_mask(txrx);
    mock_reset_counters();
    subghz_txrx_plugins_set_bundle_disabled_deferred(txrx, idx_tpms, false);
    assert(subghz_txrx_plugins_commit_disabled(txrx, initial_mask));
    assert(mock.stat_count == 1);
    assert(mock.plugin_load_count == 1);
    assert(subghz_txrx_plugins_get_bundle_status(txrx, idx_tpms) == SubGhzPluginStatusLoaded);
    assert(subghz_txrx_plugins_get_loaded_count(txrx) == 11);
    assert(subghz_txrx_plugins_get_skipped_count(txrx) == 0);

    subghz_txrx_free(txrx);

    /* Part B: Low RAM bundles are not re-probed unless heap is freed or modulation changes. */
    mock_reset_all();
    mock.free_heap = 48 * 1024;
    mock.max_free_block = 48 * 1024;
    mock.heap_cost_per_load = 8 * 1024;

    txrx = subghz_txrx_alloc();
    subghz_txrx_set_preset_internal(txrx, 433920000, 0 /* AM650 */, 0);
    subghz_txrx_plugins_load(txrx);

    size_t idx_r1 = find_bundle_index("remotes1");
    size_t idx_next = find_bundle_index("ht12x"); /* next one for 433 MHz */
    assert(subghz_txrx_plugins_get_loaded_count(txrx) == 2);
    assert(subghz_txrx_plugins_get_skipped_count(txrx) == 9);
    assert(subghz_txrx_plugins_get_bundle_status(txrx, idx_ws1) == SubGhzPluginStatusLowHeap);

    /* Disabling an unloaded Low RAM bundle frees no heap -> 0 stats for other Low RAM bundles. */
    initial_mask = subghz_txrx_plugins_get_disabled_mask(txrx);
    mock_reset_counters();
    subghz_txrx_plugins_set_bundle_disabled_deferred(txrx, idx_ws1, true);
    assert(subghz_txrx_plugins_commit_disabled(txrx, initial_mask));
    assert(mock.stat_count == 0);
    assert(mock.plugin_load_count == 0);
    assert(subghz_txrx_plugins_get_loaded_count(txrx) == 2);
    assert(subghz_txrx_plugins_get_skipped_count(txrx) == 8);
    assert(subghz_txrx_plugins_get_bundle_status(txrx, idx_next) == SubGhzPluginStatusLowHeap);

    /* Disabling a loaded bundle (remotes1) frees heap -> Low RAM bundles ARE re-probed. */
    initial_mask = subghz_txrx_plugins_get_disabled_mask(txrx);
    mock_reset_counters();
    subghz_txrx_plugins_set_bundle_disabled_deferred(txrx, idx_r1, true);
    assert(subghz_txrx_plugins_commit_disabled(txrx, initial_mask));
    assert(mock.stat_count > 0);
    assert(subghz_txrx_plugins_get_bundle_status(txrx, idx_next) == SubGhzPluginStatusLoaded);
    assert(subghz_txrx_plugins_get_loaded_count(txrx) == 2);
    assert(subghz_txrx_plugins_get_skipped_count(txrx) == 7);

    /* Switching modulation to FM476 re-probes wanted FM bundles cleanly. */
    mock_reset_counters();
    subghz_txrx_set_preset_internal(txrx, 433920000, 1 /* FM476 */, 0);
    subghz_txrx_plugins_load(txrx);
    assert(mock.stat_count > 0);
    assert(subghz_txrx_plugins_get_loaded_count(txrx) == 2);

    subghz_txrx_free(txrx);
}

int main(void) {
    init_fake_bundle_eps();
    test_fm_startup_avoids_am_preload_and_allocs_receiver_once();
    test_tx_only_builtin_and_plugin_on_demand();
    test_receive_only_files_and_band_order();
    test_built_in_bundles_are_not_loaded();
    test_built_in_bundles_follow_the_settings();
    test_environment_load_plugins_populated_skips_fap_preload();
    test_environment_load_plugins_missing_or_empty_dir_extracts_assets();
    test_plugin_skip_reasons_and_disabled_persistence();
    test_plugin_low_heap_recovery_and_busy_rx_deferral();
    test_deferred_toggle_commit_batches_sd_writes_and_reloads();
    test_select_avoids_reprobing_missing_and_low_ram_bundles();
    printf("ok: subghz loader fast paths regression tests passed\n");
    return 0;
}
