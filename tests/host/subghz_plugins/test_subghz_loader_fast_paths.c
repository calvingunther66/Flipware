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
static const SubGhzProtocol* const builtin_items[] = {&proto_raw, &proto_keeloq};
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
        if(strstr(path, subghz_plugin_bundles[i].file)) {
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
    UNUSED(file);
    UNUSED(path);
    UNUSED(access_mode);
    UNUSED(open_mode);
    return false; /* disabled_plugins.txt absent */
}

size_t storage_file_read(File* file, void* buff, size_t bytes_to_read) {
    UNUSED(file);
    UNUSED(buff);
    UNUSED(bytes_to_read);
    return 0;
}

bool storage_file_exists(Storage* storage, const char* path) {
    UNUSED(storage);
    if(strcmp(path, EXT_PATH("apps/Sub-GHz/subghz.fap")) == 0) {
        return mock.fap_exists;
    }
    return true;
}

FS_Error storage_common_stat(Storage* storage, const char* path, FileInfo* fileinfo) {
    UNUSED(storage);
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
    free(manager);
}

PluginManagerError plugin_manager_load_single(PluginManager* manager, const char* path) {
    const SubGhzProtocolPlugin* ep = find_ep_for_path(path);
    if(!ep) return PluginManagerErrorLoaderError;
    if(mock.plugin_load_count < MAX_EVENTS) {
        strncpy(mock.loaded_paths[mock.plugin_load_count], path, sizeof(mock.loaded_paths[0]) - 1);
    }
    mock.plugin_load_count++;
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
    subghz_txrx_set_plugins_follow_preset(txrx, true);
    subghz_txrx_set_preset_internal(txrx, 433920000, 1 /* FM476 */, 0);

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
    assert(strstr(mock.loaded_paths[0], "subghz_plugin_remotes2.fal") != NULL);
    assert(mock.receiver_alloc_count == 1);
    subghz_txrx_free(txrx);
}

static void test_environment_load_plugins_populated_skips_fap_preload(void) {
    mock_reset_all();
    mock.dir_exists = true;
    mock.dir_entries[0] = "subghz_plugin_ws1.fal";
    mock.dir_entries[1] = "readme.txt";
    mock.dir_entries[2] = "subghz_plugin_remotes2.fal";
    mock.dir_entry_count = 3;

    SubGhzEnvironment* env = subghz_environment_alloc();
    assert(subghz_environment_load_plugins(env));

    /* Populated directory must skip flipper_application_preload() on subghz.fap. */
    assert(mock.fap_preload_count == 0);
    assert(mock.plugin_load_count == 2);
    /* Lexicographical order preserved: remotes2 before ws1. */
    assert(strstr(mock.loaded_paths[0], "subghz_plugin_remotes2.fal") != NULL);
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

int main(void) {
    init_fake_bundle_eps();
    test_fm_startup_avoids_am_preload_and_allocs_receiver_once();
    test_tx_only_builtin_and_plugin_on_demand();
    test_environment_load_plugins_populated_skips_fap_preload();
    test_environment_load_plugins_missing_or_empty_dir_extracts_assets();
    printf("ok: subghz loader fast paths regression tests passed\n");
    return 0;
}
