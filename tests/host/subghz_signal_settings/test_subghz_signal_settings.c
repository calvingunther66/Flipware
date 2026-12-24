#include "subghz_i.h"
#include <lib/subghz/blocks/generic.h>

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// ---------------------------------------------------------------------------
// Minimal POSIX Storage + Furi record stubs for real FlipperFormat file I/O
// ---------------------------------------------------------------------------

struct Storage {
    int dummy;
};

struct File {
    FILE* fp;
    FS_Error error;
};

static struct Storage g_storage = {0};
static char g_work_dir[256] = "/tmp";
static bool g_fail_file_open = false;
static bool g_force_key_load_fail = false;

static const char* map_host_path(const char* path, char* buf, size_t buf_size) {
    if(strncmp(path, "/ext/", 5) == 0) {
        snprintf(buf, buf_size, "%s/%s", g_work_dir, path + 5);
        return buf;
    }
    return path;
}

void* furi_record_open(const char* name) {
    (void)name;
    return &g_storage;
}

void furi_record_close(const char* name) {
    (void)name;
}

size_t memmgr_heap_get_max_free_block(void) {
    return 64 * 1024;
}

File* storage_file_alloc(Storage* storage) {
    (void)storage;
    return calloc(1, sizeof(File));
}

void storage_file_free(File* file) {
    if(file) {
        if(file->fp) fclose(file->fp);
        free(file);
    }
}

bool storage_file_open(
    File* file,
    const char* path,
    FS_AccessMode access_mode,
    FS_OpenMode open_mode) {
    (void)access_mode;
    if(g_fail_file_open) {
        file->fp = NULL;
        file->error = FSE_DENIED;
        return false;
    }
    char mapped[512];
    const char* real_path = map_host_path(path, mapped, sizeof(mapped));
    const char* mode = "r+b";
    if(open_mode == FSOM_CREATE_ALWAYS || open_mode == FSOM_CREATE_NEW) {
        mode = "w+b";
    } else if(open_mode == FSOM_OPEN_ALWAYS) {
        FILE* f = fopen(real_path, "r+b");
        if(!f) f = fopen(real_path, "w+b");
        file->fp = f;
        file->error = f ? FSE_OK : FSE_NOT_EXIST;
        return f != NULL;
    }
    file->fp = fopen(real_path, mode);
    file->error = file->fp ? FSE_OK : FSE_NOT_EXIST;
    return file->fp != NULL;
}

bool storage_file_close(File* file) {
    if(file && file->fp) {
        fclose(file->fp);
        file->fp = NULL;
    }
    return true;
}

size_t storage_file_read(File* file, void* buff, size_t bytes_to_read) {
    if(!file || !file->fp) return 0;
    return fread(buff, 1, bytes_to_read, file->fp);
}

size_t storage_file_write(File* file, const void* buff, size_t bytes_to_write) {
    if(!file || !file->fp) return 0;
    size_t n = fwrite(buff, 1, bytes_to_write, file->fp);
    fflush(file->fp);
    return n;
}

bool storage_file_seek(File* file, uint32_t offset, bool from_start) {
    if(!file || !file->fp) return false;
    return fseek(file->fp, (long)offset, from_start ? SEEK_SET : SEEK_CUR) == 0;
}

uint64_t storage_file_tell(File* file) {
    if(!file || !file->fp) return 0;
    long pos = ftell(file->fp);
    return pos < 0 ? 0 : (uint64_t)pos;
}

uint64_t storage_file_size(File* file) {
    if(!file || !file->fp) return 0;
    long cur = ftell(file->fp);
    fseek(file->fp, 0, SEEK_END);
    long sz = ftell(file->fp);
    fseek(file->fp, cur, SEEK_SET);
    return sz < 0 ? 0 : (uint64_t)sz;
}

bool storage_file_truncate(File* file) {
    if(!file || !file->fp) return false;
    fflush(file->fp);
    long pos = ftell(file->fp);
    return ftruncate(fileno(file->fp), pos) == 0;
}

bool storage_file_eof(File* file) {
    if(!file || !file->fp) return true;
    return storage_file_tell(file) >= storage_file_size(file);
}

FS_Error storage_file_get_error(File* file) {
    return file ? file->error : FSE_INVALID_PARAMETER;
}

FS_Error storage_common_remove(Storage* storage, const char* path) {
    (void)storage;
    char mapped[512];
    const char* real_path = map_host_path(path, mapped, sizeof(mapped));
    return unlink(real_path) == 0 ? FSE_OK : FSE_NOT_EXIST;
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
    (void)fileextension;
    (void)max_len;
    furi_string_printf((FuriString*)nextfilename, "%s_tmp", filename);
    return true;
}

// Scene entrypoints from production files
void subghz_scene_receiver_config_on_enter(void* context);
bool subghz_scene_receiver_config_on_event(void* context, SceneManagerEvent event);
void subghz_scene_receiver_config_on_exit(void* context);

void subghz_scene_signal_settings_on_enter(void* context);
bool subghz_scene_signal_settings_on_event(void* context, SceneManagerEvent event);
void subghz_scene_signal_settings_on_exit(void* context);

void subghz_scene_saved_menu_on_enter(void* context);
bool subghz_scene_saved_menu_on_event(void* context, SceneManagerEvent event);
void subghz_scene_saved_menu_on_exit(void* context);

// ---------------------------------------------------------------------------
// Host stubs for GUI, SceneManager, ViewDispatcher, SubGhzSetting, SubGhzTxRx
// ---------------------------------------------------------------------------

struct VariableItem {
    char label[64];
    char text[64];
    uint8_t values_count;
    uint8_t current_index;
    bool locked;
    VariableItemChangeCallback change_cb;
    void* context;
};

#define MAX_VAR_ITEMS 32
struct VariableItemList {
    VariableItem items[MAX_VAR_ITEMS];
    size_t count;
    uint8_t selected;
    VariableItemListEnterCallback enter_cb;
    void* enter_ctx;
};

struct ByteInput {
    char header[128];
    ByteInputCallback cb;
    void* ctx;
    uint8_t* bytes;
    uint8_t bytes_count;
};

struct NumberInput {
    char header[128];
    NumberInputCallback cb;
    void* ctx;
    int32_t current_number;
    int32_t min_value;
    int32_t max_value;
};

struct Popup {
    char header[64];
    char text[128];
    PopupCallback cb;
    void* ctx;
    uint32_t timeout_ms;
    bool timeout_enabled;
};

#define MAX_SUBMENU_ITEMS 16
typedef struct {
    char label[64];
    uint32_t index;
    SubmenuItemCallback cb;
    void* ctx;
    bool locked;
} SubmenuItem;

struct Submenu {
    SubmenuItem items[MAX_SUBMENU_ITEMS];
    size_t count;
    uint32_t selected;
};

struct ViewDispatcher {
    uint32_t current_view;
    uint32_t last_event;
    bool has_event;
};

struct SceneManager {
    uint32_t state[SubGhzSceneNum];
    uint32_t previous_calls;
    uint32_t next_scene_id;
};

typedef struct {
    const char* name;
    uint8_t data[8];
    size_t data_size;
} TestPreset;

struct SubGhzSetting {
    uint32_t freqs[5];
    size_t freq_count;
    uint32_t default_freq_idx;
    TestPreset presets[8];
    size_t preset_count;
};

struct SubGhzTxRx {
    SubGhzSetting* setting;
    SubGhzRadioPreset preset;
    SubGhzHopperState hopper_state;
    SubGhzSpeakerState speaker_state;
    SubGhzProtocolDecoderBase* decoder;
    FlipperFormat* fff_data;
    bool block_315_tx;
};

struct SubGhzProtocolDecoderBase {
    int dummy;
};

struct SubGhzThresholdRssi {
    float val;
};

struct SubGhzHistory {
    uint16_t count;
};

SubGhzBlockGenericGlobal subghz_block_generic_global;
static bool g_debug_enabled = false;
static int32_t g_rolling_counter_mult = 1;
static int g_tx_start_calls = 0;
static int g_txrx_stop_calls = 0;
static int g_save_to_file_calls = 0;
static int g_key_load_calls = 0;
static int g_freq_error_calls = 0;
static SubGhzTx g_last_freq_error = SubGhzTxAllowed;
static bool g_deserialize_sets_counter = false;
static bool g_deserialize_sets_button = false;
static uint8_t g_deserialize_btn_val = 0xA;
static uint32_t g_released_views_mask = 0;

void subghz_block_generic_global_reset(void* p) {
    (void)p;
    memset(&subghz_block_generic_global, 0, sizeof(subghz_block_generic_global));
}

void subghz_block_generic_global_counter_override_set(uint32_t counter) {
    subghz_block_generic_global.new_cnt = counter;
    subghz_block_generic_global.cnt_need_override = true;
}

void subghz_block_generic_global_button_override_set(uint8_t button) {
    subghz_block_generic_global.new_btn = button;
    subghz_block_generic_global.btn_need_override = true;
}

bool furi_hal_rtc_is_flag_set(FuriHalRtcFlag flag) {
    if(flag == FuriHalRtcFlagDebug) return g_debug_enabled;
    return false;
}

int32_t furi_hal_subghz_get_rolling_counter_mult(void) {
    return g_rolling_counter_mult;
}

void furi_hal_subghz_set_rolling_counter_mult(int32_t mult) {
    g_rolling_counter_mult = mult;
}

void view_dispatcher_send_custom_event(ViewDispatcher* vd, uint32_t event) {
    vd->last_event = event;
    vd->has_event = true;
}

void view_dispatcher_switch_to_view(ViewDispatcher* vd, uint32_t view_id) {
    vd->current_view = view_id;
}

uint32_t scene_manager_get_scene_state(const SceneManager* sm, uint32_t scene_id) {
    return sm->state[scene_id];
}

void scene_manager_set_scene_state(SceneManager* sm, uint32_t scene_id, uint32_t state) {
    sm->state[scene_id] = state;
}

void scene_manager_next_scene(SceneManager* sm, uint32_t next_scene) {
    sm->next_scene_id = next_scene;
}

bool scene_manager_previous_scene(SceneManager* sm) {
    sm->previous_calls++;
    return true;
}

VariableItemList* subghz_get_variable_item_list(SubGhz* subghz) {
    if(!subghz->variable_item_list) {
        subghz->variable_item_list = calloc(1, sizeof(VariableItemList));
    }
    return subghz->variable_item_list;
}

ByteInput* subghz_get_byte_input(SubGhz* subghz) {
    if(!subghz->byte_input) {
        subghz->byte_input = calloc(1, sizeof(ByteInput));
    }
    return subghz->byte_input;
}

NumberInput* subghz_get_number_input(SubGhz* subghz) {
    if(!subghz->number_input) {
        subghz->number_input = calloc(1, sizeof(NumberInput));
    }
    return subghz->number_input;
}

Popup* subghz_get_popup(SubGhz* subghz) {
    if(!subghz->popup) {
        subghz->popup = calloc(1, sizeof(Popup));
    }
    return subghz->popup;
}

void subghz_release_lazy_view(SubGhz* subghz, SubGhzViewId view_id) {
    g_released_views_mask |= (1u << view_id);
    switch(view_id) {
    case SubGhzViewIdVariableItemList:
        free(subghz->variable_item_list);
        subghz->variable_item_list = NULL;
        break;
    case SubGhzViewIdByteInput:
        free(subghz->byte_input);
        subghz->byte_input = NULL;
        break;
    case SubGhzViewIdNumberInput:
        free(subghz->number_input);
        subghz->number_input = NULL;
        break;
    case SubGhzViewIdPopup:
        free(subghz->popup);
        subghz->popup = NULL;
        break;
    default:
        break;
    }
}

VariableItem* variable_item_list_add(
    VariableItemList* list,
    const char* label,
    uint8_t values_count,
    VariableItemChangeCallback change_cb,
    void* context) {
    assert(list->count < MAX_VAR_ITEMS);
    VariableItem* item = &list->items[list->count++];
    memset(item, 0, sizeof(*item));
    snprintf(item->label, sizeof(item->label), "%s", label);
    item->values_count = values_count;
    item->change_cb = change_cb;
    item->context = context;
    return item;
}

VariableItem* variable_item_list_get(VariableItemList* list, uint8_t position) {
    assert(position < list->count);
    return &list->items[position];
}

void variable_item_list_set_enter_callback(
    VariableItemList* list,
    VariableItemListEnterCallback cb,
    void* context) {
    list->enter_cb = cb;
    list->enter_ctx = context;
}

void variable_item_list_set_selected_item(VariableItemList* list, uint8_t index) {
    list->selected = index;
}

void variable_item_list_reset(VariableItemList* list) {
    list->count = 0;
    list->enter_cb = NULL;
    list->enter_ctx = NULL;
}

void* variable_item_get_context(VariableItem* item) {
    return item->context;
}

uint8_t variable_item_get_current_value_index(VariableItem* item) {
    return item->current_index;
}

void variable_item_set_current_value_index(VariableItem* item, uint8_t index) {
    item->current_index = index;
}

void variable_item_set_current_value_text(VariableItem* item, const char* text) {
    snprintf(item->text, sizeof(item->text), "%s", text);
}

void variable_item_set_item_label(VariableItem* item, const char* label) {
    snprintf(item->label, sizeof(item->label), "%s", label);
}

void variable_item_set_locked(VariableItem* item, bool locked, const char* msg) {
    (void)msg;
    item->locked = locked;
}

void byte_input_set_header_text(ByteInput* bi, const char* text) {
    snprintf(bi->header, sizeof(bi->header), "%s", text);
}

void byte_input_set_result_callback(
    ByteInput* bi,
    ByteInputCallback input_cb,
    void* changed_cb,
    void* context,
    uint8_t* bytes,
    uint8_t bytes_count) {
    (void)changed_cb;
    bi->cb = input_cb;
    bi->ctx = context;
    bi->bytes = bytes;
    bi->bytes_count = bytes_count;
}

void number_input_set_header_text(NumberInput* ni, const char* text) {
    snprintf(ni->header, sizeof(ni->header), "%s", text);
}

void number_input_set_result_callback(
    NumberInput* ni,
    NumberInputCallback input_cb,
    void* context,
    int32_t current_number,
    int32_t min_value,
    int32_t max_value) {
    ni->cb = input_cb;
    ni->ctx = context;
    ni->current_number = current_number;
    ni->min_value = min_value;
    ni->max_value = max_value;
}

void popup_set_header(
    Popup* popup,
    const char* text,
    uint8_t x,
    uint8_t y,
    Align horizontal,
    Align vertical) {
    (void)x;
    (void)y;
    (void)horizontal;
    (void)vertical;
    snprintf(popup->header, sizeof(popup->header), "%s", text);
}

void popup_set_text(
    Popup* popup,
    const char* text,
    uint8_t x,
    uint8_t y,
    Align horizontal,
    Align vertical) {
    (void)x;
    (void)y;
    (void)horizontal;
    (void)vertical;
    snprintf(popup->text, sizeof(popup->text), "%s", text);
}

void popup_set_callback(Popup* popup, PopupCallback callback) {
    popup->cb = callback;
}

void popup_set_context(Popup* popup, void* context) {
    popup->ctx = context;
}

void popup_set_timeout(Popup* popup, uint32_t timeout_ms) {
    popup->timeout_ms = timeout_ms;
}

void popup_enable_timeout(Popup* popup) {
    popup->timeout_enabled = true;
}

void popup_reset(Popup* popup) {
    memset(popup, 0, sizeof(*popup));
}

void submenu_add_item(
    Submenu* submenu,
    const char* label,
    uint32_t index,
    SubmenuItemCallback callback,
    void* callback_context) {
    assert(submenu->count < MAX_SUBMENU_ITEMS);
    SubmenuItem* item = &submenu->items[submenu->count++];
    memset(item, 0, sizeof(*item));
    snprintf(item->label, sizeof(item->label), "%s", label);
    item->index = index;
    item->cb = callback;
    item->ctx = callback_context;
}

void submenu_add_lockable_item(
    Submenu* submenu,
    const char* label,
    uint32_t index,
    SubmenuItemCallback callback,
    void* callback_context,
    bool locked,
    const char* locked_message) {
    (void)locked_message;
    submenu_add_item(submenu, label, index, callback, callback_context);
    submenu->items[submenu->count - 1].locked = locked;
}

void submenu_set_selected_item(Submenu* submenu, uint32_t index) {
    submenu->selected = index;
}

void submenu_reset(Submenu* submenu) {
    submenu->count = 0;
}

float subghz_txrx_get_latitude(SubGhzTxRx* txrx) {
    (void)txrx;
    return NAN;
}

float subghz_txrx_get_longitude(SubGhzTxRx* txrx) {
    (void)txrx;
    return NAN;
}

size_t subghz_setting_get_frequency_count(SubGhzSetting* setting) {
    return setting->freq_count;
}

uint32_t subghz_setting_get_frequency(SubGhzSetting* setting, size_t idx) {
    assert(idx < setting->freq_count);
    return setting->freqs[idx];
}

uint32_t subghz_setting_get_frequency_default_index(SubGhzSetting* setting) {
    return setting->default_freq_idx;
}

uint32_t subghz_setting_get_default_frequency(SubGhzSetting* setting) {
    return setting->freqs[setting->default_freq_idx];
}

void subghz_setting_set_default_frequency(SubGhzSetting* setting, uint32_t freq) {
    for(size_t i = 0; i < setting->freq_count; i++) {
        if(setting->freqs[i] == freq) {
            setting->default_freq_idx = (uint32_t)i;
            return;
        }
    }
}

size_t subghz_setting_get_preset_count(SubGhzSetting* setting) {
    return setting->preset_count;
}

const char* subghz_setting_get_preset_name(SubGhzSetting* setting, size_t idx) {
    assert(idx < setting->preset_count);
    return setting->presets[idx].name;
}

int subghz_setting_get_inx_preset_by_name(SubGhzSetting* setting, const char* name) {
    for(size_t i = 0; i < setting->preset_count; i++) {
        if(!strcmp(setting->presets[i].name, name)) return (int)i;
    }
    return 0;
}

uint8_t* subghz_setting_get_preset_data(SubGhzSetting* setting, size_t idx) {
    assert(idx < setting->preset_count);
    return setting->presets[idx].data;
}

size_t subghz_setting_get_preset_data_size(SubGhzSetting* setting, size_t idx) {
    assert(idx < setting->preset_count);
    return setting->presets[idx].data_size;
}

SubGhzSetting* subghz_txrx_get_setting(SubGhzTxRx* txrx) {
    return txrx->setting;
}

SubGhzRadioPreset subghz_txrx_get_preset(SubGhzTxRx* txrx) {
    return txrx->preset;
}

void subghz_txrx_set_preset(
    SubGhzTxRx* txrx,
    const char* preset_name,
    uint32_t frequency,
    float lat,
    float lon,
    uint8_t* data,
    size_t data_size) {
    furi_string_set_str(txrx->preset.name, preset_name);
    txrx->preset.frequency = frequency;
    txrx->preset.latitude = lat;
    txrx->preset.longitude = lon;
    txrx->preset.data = data;
    txrx->preset.data_size = data_size;
}

const char* subghz_txrx_set_preset_internal(
    SubGhzTxRx* txrx,
    uint32_t frequency,
    uint8_t index,
    uint8_t tx_power) {
    (void)tx_power;
    const char* name = subghz_setting_get_preset_name(txrx->setting, index);
    subghz_txrx_set_preset(
        txrx,
        name,
        frequency,
        NAN,
        NAN,
        subghz_setting_get_preset_data(txrx->setting, index),
        subghz_setting_get_preset_data_size(txrx->setting, index));
    return name;
}

uint8_t* subghz_txrx_set_tx_power(uint8_t* data, size_t data_size, uint8_t tx_power) {
    (void)data_size;
    (void)tx_power;
    return data;
}

const char* subghz_txrx_get_preset_name(SubGhzTxRx* txrx, const char* preset) {
    (void)txrx;
    if(!strcmp(preset, "FuriHalSubGhzPresetOok270Async")) return "AM270";
    if(!strcmp(preset, "FuriHalSubGhzPresetOok650Async")) return "AM650";
    if(!strcmp(preset, "FuriHalSubGhzPreset2FSKDev238Async")) return "FM238";
    if(!strcmp(preset, "FuriHalSubGhzPreset2FSKDev12KAsync")) return "FM12K";
    if(!strcmp(preset, "FuriHalSubGhzPreset2FSKDev476Async")) return "FM476";
    if(!strcmp(preset, "FuriHalSubGhzPresetCustom")) return "CUSTOM";
    return "";
}

const char* subghz_txrx_get_preset_name_long(SubGhzTxRx* txrx, const char* preset_name) {
    (void)txrx;
    if(!strcmp(preset_name, "AM270")) return "FuriHalSubGhzPresetOok270Async";
    if(!strcmp(preset_name, "AM650")) return "FuriHalSubGhzPresetOok650Async";
    if(!strcmp(preset_name, "FM238")) return "FuriHalSubGhzPreset2FSKDev238Async";
    if(!strcmp(preset_name, "FM12K")) return "FuriHalSubGhzPreset2FSKDev12KAsync";
    if(!strcmp(preset_name, "FM476")) return "FuriHalSubGhzPreset2FSKDev476Async";
    return "FuriHalSubGhzPresetCustom";
}

SubGhzHopperState subghz_txrx_hopper_get_state(SubGhzTxRx* txrx) {
    return txrx->hopper_state;
}

void subghz_txrx_hopper_set_state(SubGhzTxRx* txrx, SubGhzHopperState state) {
    txrx->hopper_state = state;
}

SubGhzSpeakerState subghz_txrx_speaker_get_state(SubGhzTxRx* txrx) {
    return txrx->speaker_state;
}

void subghz_txrx_speaker_set_state(SubGhzTxRx* txrx, SubGhzSpeakerState state) {
    txrx->speaker_state = state;
}

void subghz_txrx_receiver_set_filter(SubGhzTxRx* txrx, SubGhzProtocolFlag filter) {
    (void)txrx;
    (void)filter;
}

void subghz_txrx_receiver_set_ignore_filter(SubGhzTxRx* txrx, SubGhzProtocolFilter filter) {
    (void)txrx;
    (void)filter;
}

bool subghz_txrx_radio_device_is_frequency_valid(SubGhzTxRx* txrx, uint32_t value) {
    (void)txrx;
    return (value >= 281000000 && value <= 361000000) ||
           (value >= 378000000 && value <= 481000000) ||
           (value >= 749000000 && value <= 962000000);
}

SubGhzTx subghz_txrx_radio_device_check_tx(SubGhzTxRx* txrx, uint32_t value) {
    if(!subghz_txrx_radio_device_is_frequency_valid(txrx, value)) return SubGhzTxUnsupported;
    if(txrx->block_315_tx && value >= 281000000 && value <= 361000000) {
        return SubGhzTxBlockedRegion;
    }
    return SubGhzTxAllowed;
}

size_t subghz_txrx_plugins_get_skipped_count(SubGhzTxRx* txrx) {
    (void)txrx;
    return 0;
}

size_t subghz_txrx_plugins_get_loaded_count(SubGhzTxRx* txrx) {
    (void)txrx;
    return 14;
}

size_t subghz_txrx_plugins_get_bundle_count(SubGhzTxRx* txrx) {
    (void)txrx;
    return 14;
}

SubGhzProtocolDecoderBase* subghz_txrx_get_decoder(SubGhzTxRx* txrx) {
    return txrx->decoder;
}

FlipperFormat* subghz_txrx_get_fff_data(SubGhzTxRx* txrx) {
    return txrx->fff_data;
}

void subghz_txrx_stop(SubGhzTxRx* txrx) {
    (void)txrx;
    g_txrx_stop_calls++;
}

SubGhzProtocolStatus subghz_protocol_decoder_base_deserialize(
    SubGhzProtocolDecoderBase* decoder,
    FlipperFormat* fff) {
    (void)decoder;
    (void)fff;
    subghz_block_generic_global.cnt_is_available = g_deserialize_sets_counter;
    subghz_block_generic_global.cnt_length_bit = 16;
    subghz_block_generic_global.current_cnt = 0x1234;
    subghz_block_generic_global.btn_is_available = g_deserialize_sets_button;
    subghz_block_generic_global.btn_length_bit = 4;
    subghz_block_generic_global.current_btn = g_deserialize_btn_val;
    return SubGhzProtocolStatusOk;
}

void subghz_protocol_decoder_base_get_string(
    SubGhzProtocolDecoderBase* decoder,
    FuriString* output) {
    (void)decoder;
    furi_string_set_str(output, "Decoded");
}

void subghz_threshold_rssi_set(SubGhzThresholdRssi* rssi, float val) {
    rssi->val = val;
}

float subghz_threshold_rssi_get(SubGhzThresholdRssi* rssi) {
    return rssi->val;
}

uint16_t subghz_history_get_last_index(SubGhzHistory* history) {
    return history->count;
}

void subghz_history_remove_duplicates(SubGhzHistory* history) {
    (void)history;
}

bool subghz_last_settings_save(SubGhzLastSettings* settings) {
    (void)settings;
    return true;
}

void subghz_rx_key_state_set(SubGhz* subghz, SubGhzRxKeyState state) {
    (void)subghz;
    (void)state;
}

void subghz_lock(SubGhz* subghz) {
    (void)subghz;
}

// Simulates real subghz_key_load sequential parsing of Frequency -> Preset -> Custom_preset_data -> Protocol!
bool subghz_key_load(SubGhz* subghz, const char* file_path, bool show_dialog) {
    (void)show_dialog;
    g_key_load_calls++;
    if(g_force_key_load_fail) return false;

    Storage* storage = furi_record_open(RECORD_STORAGE);
    FlipperFormat* fff = flipper_format_file_alloc(storage);
    FuriString* tmp = furi_string_alloc();
    uint32_t version = 0;
    uint32_t freq = 0;
    bool ok = false;

    do {
        if(!flipper_format_file_open_existing(fff, file_path)) break;
        if(!flipper_format_read_header(fff, tmp, &version)) break;
        if(!flipper_format_read_uint32(fff, "Frequency", &freq, 1)) break;
        if(!subghz_txrx_radio_device_is_frequency_valid(subghz->txrx, freq)) break;
        if(subghz_txrx_radio_device_check_tx(subghz->txrx, freq) != SubGhzTxAllowed) break;
        if(!flipper_format_read_string(fff, "Preset", tmp)) break;
        const char* short_name =
            subghz_txrx_get_preset_name(subghz->txrx, furi_string_get_cstr(tmp));
        if(short_name[0] == '\0') break;
        if(!strcmp(short_name, "CUSTOM")) {
            uint32_t count = 0;
            if(!flipper_format_get_value_count(fff, "Custom_preset_data", &count)) break;
            if(count == 0 || (count % 2) != 0) break;
            uint8_t* buf = malloc(count);
            bool read_ok = flipper_format_read_hex(fff, "Custom_preset_data", buf, count);
            free(buf);
            if(!read_ok) break;
        }
        // Crucial: Protocol MUST still be readable sequentially after Preset / Custom_preset_data!
        if(!flipper_format_read_string(fff, "Protocol", tmp)) break;

        furi_string_set_str(subghz->txrx->preset.name, short_name);
        subghz->txrx->preset.frequency = freq;
        ok = true;
    } while(false);

    flipper_format_file_close(fff);
    flipper_format_free(fff);
    furi_string_free(tmp);
    furi_record_close(RECORD_STORAGE);
    return ok;
}

bool subghz_tx_start(SubGhz* subghz, FlipperFormat* flipper_format) {
    (void)subghz;
    (void)flipper_format;
    g_tx_start_calls++;
    return true;
}

void subghz_save_to_file(void* context) {
    (void)context;
    g_save_to_file_calls++;
}

void subghz_dialog_message_freq_error(SubGhz* subghz, SubGhzTx can_tx) {
    (void)subghz;
    g_freq_error_calls++;
    g_last_freq_error = can_tx;
}

SubGhzLoadTypeFile subghz_get_load_type_file(SubGhz* subghz) {
    return subghz->load_type_file;
}

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

static void dispatch_pending_event(SubGhz* subghz, bool (*on_event)(void*, SceneManagerEvent)) {
    if(subghz->view_dispatcher->has_event) {
        uint32_t ev = subghz->view_dispatcher->last_event;
        subghz->view_dispatcher->has_event = false;
        SceneManagerEvent sme = {.type = SceneManagerEventTypeCustom, .event = ev};
        assert(on_event(subghz, sme));
    }
}

static void write_file_text(const char* path, const char* content) {
    FILE* f = fopen(path, "wb");
    assert(f != NULL);
    assert(fwrite(content, 1, strlen(content), f) == strlen(content));
    fclose(f);
}

static char* read_file_text(const char* path) {
    FILE* f = fopen(path, "rb");
    assert(f != NULL);
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    assert(sz >= 0);
    fseek(f, 0, SEEK_SET);
    char* buf = malloc((size_t)sz + 1);
    assert(buf != NULL);
    assert(fread(buf, 1, (size_t)sz, f) == (size_t)sz);
    buf[sz] = '\0';
    fclose(f);
    return buf;
}

static void init_subghz(
    SubGhz* subghz,
    SubGhzSetting* setting,
    SubGhzTxRx* txrx,
    SubGhzLastSettings* last_settings,
    ViewDispatcher* vd,
    SceneManager* sm,
    SubGhzThresholdRssi* rssi,
    SubGhzHistory* history,
    SubGhzProtocolDecoderBase* decoder) {
    memset(subghz, 0, sizeof(*subghz));
    memset(setting, 0, sizeof(*setting));
    memset(txrx, 0, sizeof(*txrx));
    memset(last_settings, 0, sizeof(*last_settings));
    memset(vd, 0, sizeof(*vd));
    memset(sm, 0, sizeof(*sm));
    memset(rssi, 0, sizeof(*rssi));
    memset(history, 0, sizeof(*history));
    memset(decoder, 0, sizeof(*decoder));

    setting->freqs[0] = 315000000;
    setting->freqs[1] = 433920000;
    setting->freqs[2] = 434420000;
    setting->freqs[3] = 868350000;
    setting->freq_count = 4;
    setting->default_freq_idx = 1;

    setting->presets[0] =
        (TestPreset){"AM270", {0x02, 0x0D, 0x00, 0x00, 0xC0, 0x00, 0x00, 0x00}, 8};
    setting->presets[1] =
        (TestPreset){"AM650", {0x02, 0x0D, 0x00, 0x00, 0xC0, 0x00, 0x00, 0x00}, 8};
    setting->presets[2] =
        (TestPreset){"FM238", {0x02, 0x0D, 0x00, 0x00, 0x00, 0xC0, 0x00, 0x00}, 8};
    setting->presets[3] =
        (TestPreset){"FM476", {0x02, 0x0D, 0x00, 0x00, 0x00, 0xC0, 0x00, 0x00}, 8};
    setting->presets[4] =
        (TestPreset){"FM12K", {0x02, 0x0D, 0x00, 0x00, 0x00, 0xC0, 0x00, 0x00}, 8};
    setting->presets[5] =
        (TestPreset){"FM95", {0x02, 0x0D, 0x15, 0x24, 0x00, 0x00, 0xC0, 0x00}, 8};
    setting->presets[6] =
        (TestPreset){"FM15k", {0x02, 0x0D, 0x15, 0x32, 0x00, 0x00, 0xC5, 0xC0}, 8};
    setting->preset_count = 7;

    txrx->setting = setting;
    txrx->preset.name = furi_string_alloc_set_str("AM650");
    txrx->preset.frequency = 433920000;
    txrx->preset.data = setting->presets[1].data;
    txrx->preset.data_size = setting->presets[1].data_size;
    txrx->hopper_state = SubGhzHopperStateOFF;
    txrx->speaker_state = SubGhzSpeakerStateShutdown;
    txrx->decoder = decoder;

    last_settings->frequency = 433920000;
    last_settings->preset_index = 1;
    last_settings->hopping_threshold = -90.0f;

    subghz->txrx = txrx;
    subghz->last_settings = last_settings;
    subghz->view_dispatcher = vd;
    subghz->scene_manager = sm;
    subghz->threshold_rssi = rssi;
    subghz->history = history;
    subghz->file_path = furi_string_alloc();
    subghz->filter = SubGhzProtocolFlag_Decodable;
    subghz->load_type_file = SubGhzLoadTypeFileKey;
}

static void cleanup_subghz(SubGhz* subghz) {
    furi_string_free(subghz->txrx->preset.name);
    furi_string_free(subghz->file_path);
}

// ---------------------------------------------------------------------------
// Tests
// ---------------------------------------------------------------------------

static void test_receiver_config_manual_frequency(void) {
    SubGhz subghz;
    SubGhzSetting setting;
    SubGhzTxRx txrx;
    SubGhzLastSettings last_settings;
    ViewDispatcher vd;
    SceneManager sm;
    SubGhzThresholdRssi rssi;
    SubGhzHistory history;
    SubGhzProtocolDecoderBase decoder;
    init_subghz(&subghz, &setting, &txrx, &last_settings, &vd, &sm, &rssi, &history, &decoder);

    // 1. Debug OFF + Hopping OFF: OK on Frequency must NOT open NumberInput
    g_debug_enabled = false;
    subghz_scene_receiver_config_on_enter(&subghz);
    assert(subghz.variable_item_list->enter_cb != NULL);
    subghz.variable_item_list->enter_cb(subghz.variable_item_list->enter_ctx, 0);
    assert(!vd.has_event);
    assert(subghz.number_input == NULL);

    // 2. Debug ON + Hopping ON: OK on Frequency must NOT open NumberInput
    g_debug_enabled = true;
    txrx.hopper_state = SubGhzHopperStateRunning;
    subghz.variable_item_list->enter_cb(subghz.variable_item_list->enter_ctx, 0);
    assert(!vd.has_event);
    assert(subghz.number_input == NULL);

    // 3. Debug ON + Hopping OFF: OK on Frequency opens NumberInput with current freq in kHz
    txrx.hopper_state = SubGhzHopperStateOFF;
    subghz.variable_item_list->enter_cb(subghz.variable_item_list->enter_ctx, 0);
    assert(vd.has_event && vd.last_event == SubGhzCustomEventSceneSettingFrequency);
    dispatch_pending_event(&subghz, subghz_scene_receiver_config_on_event);
    assert(vd.current_view == SubGhzViewIdNumberInput);
    assert(subghz.number_input != NULL);
    assert(subghz.number_input->current_number == 433920);

    // 4. Enter valid off-center frequency 433925 kHz -> updates txrx, last_settings, label
    subghz.number_input->cb(subghz.number_input->ctx, 433925);
    assert(vd.has_event && vd.last_event == SubGhzCustomEventNumberInputDone);
    dispatch_pending_event(&subghz, subghz_scene_receiver_config_on_event);
    assert(vd.current_view == SubGhzViewIdVariableItemList);
    assert(txrx.preset.frequency == 433925000);
    assert(last_settings.frequency == 433925000);
    assert(strcmp(variable_item_list_get(subghz.variable_item_list, 0)->text, "433.925") == 0);

    // 5. Enter unsupported frequency 500000 kHz -> rejected with Popup, previous freq preserved
    subghz.variable_item_list->enter_cb(subghz.variable_item_list->enter_ctx, 0);
    dispatch_pending_event(&subghz, subghz_scene_receiver_config_on_event);
    assert(vd.current_view == SubGhzViewIdNumberInput);
    subghz.number_input->cb(subghz.number_input->ctx, 500000);
    assert(vd.has_event && vd.last_event == SubGhzCustomEventNumberInputError);
    dispatch_pending_event(&subghz, subghz_scene_receiver_config_on_event);
    assert(vd.current_view == SubGhzViewIdPopup);
    assert(txrx.preset.frequency == 433925000);
    assert(last_settings.frequency == 433925000);

    // Back from Popup -> NumberInput, Back from NumberInput -> VariableItemList
    SceneManagerEvent back_ev = {.type = SceneManagerEventTypeBack, .event = 0};
    assert(subghz_scene_receiver_config_on_event(&subghz, back_ev));
    assert(vd.current_view == SubGhzViewIdNumberInput);

    // Popup timeout runs on the timer thread: it only posts an event, the scene switches the view
    subghz.number_input->cb(subghz.number_input->ctx, 500000);
    dispatch_pending_event(&subghz, subghz_scene_receiver_config_on_event);
    assert(vd.current_view == SubGhzViewIdPopup);
    subghz.popup->cb(subghz.popup->ctx);
    assert(vd.current_view == SubGhzViewIdPopup);
    assert(vd.has_event && vd.last_event == SubGhzCustomEventNumberInputRetry);
    dispatch_pending_event(&subghz, subghz_scene_receiver_config_on_event);
    assert(vd.current_view == SubGhzViewIdNumberInput);
    assert(subghz_scene_receiver_config_on_event(&subghz, back_ev));
    // A late timeout after leaving the popup must not reopen the number input
    SceneManagerEvent retry_ev = {
        .type = SceneManagerEventTypeCustom, .event = SubGhzCustomEventNumberInputRetry};
    assert(subghz_scene_receiver_config_on_event(&subghz, retry_ev));
    assert(vd.current_view == SubGhzViewIdVariableItemList);
    // Back from VariableItemList is NOT consumed (exits scene)
    assert(!subghz_scene_receiver_config_on_event(&subghz, back_ev));

    // Exit releases lazy views (VariableItemList, NumberInput, Popup)
    g_released_views_mask = 0;
    subghz_scene_receiver_config_on_exit(&subghz);
    assert(subghz.variable_item_list == NULL);
    assert(subghz.number_input == NULL);
    assert(subghz.popup == NULL);
    assert(g_released_views_mask & (1u << SubGhzViewIdNumberInput));
    assert(g_released_views_mask & (1u << SubGhzViewIdPopup));

    // 6. Re-entering displays non-preset frequency 433.925 accurately (does NOT reset to 433.92)
    subghz_scene_receiver_config_on_enter(&subghz);
    assert(strcmp(variable_item_list_get(subghz.variable_item_list, 0)->text, "433.925") == 0);
    subghz_scene_receiver_config_on_exit(&subghz);

    // 7. ReadRAW config mode also registers enter callback and opens NumberInput
    sm.state[SubGhzSceneReadRAW] = SubGhzCustomEventManagerSet;
    subghz_scene_receiver_config_on_enter(&subghz);
    assert(subghz.variable_item_list->enter_cb != NULL);
    subghz.variable_item_list->enter_cb(subghz.variable_item_list->enter_ctx, 0);
    assert(vd.has_event && vd.last_event == SubGhzCustomEventSceneSettingFrequency);
    dispatch_pending_event(&subghz, subghz_scene_receiver_config_on_event);
    assert(vd.current_view == SubGhzViewIdNumberInput);
    subghz_scene_receiver_config_on_exit(&subghz);

    cleanup_subghz(&subghz);
    printf("PASS test_receiver_config_manual_frequency\n");
}

static void test_signal_settings_full(const char* work_dir) {
    SubGhz subghz;
    SubGhzSetting setting;
    SubGhzTxRx txrx;
    SubGhzLastSettings last_settings;
    ViewDispatcher vd;
    SceneManager sm;
    SubGhzThresholdRssi rssi;
    SubGhzHistory history;
    SubGhzProtocolDecoderBase decoder;
    init_subghz(&subghz, &setting, &txrx, &last_settings, &vd, &sm, &rssi, &history, &decoder);

    char sub_path[512];
    snprintf(sub_path, sizeof(sub_path), "%s/static_test.sub", work_dir);
    write_file_text(
        sub_path,
        "Filetype: Flipper SubGhz Key File\n"
        "Version: 1\n"
        "Frequency: 433920000\n"
        "Preset: FuriHalSubGhzPresetOok650Async\n"
        "Protocol: Princeton\n"
        "Bit: 24\n"
        "Key: 00 00 00 00 00 12 34 56\n"
        "TE: 400\n");
    furi_string_set_str(subghz.file_path, sub_path);
    txrx.block_315_tx = true;

    // 1. Static protocol (button available, counter unavailable): opens without asserting!
    g_deserialize_sets_counter = false;
    g_deserialize_sets_button = true;
    g_deserialize_btn_val = 0x5;
    subghz_scene_signal_settings_on_enter(&subghz);
    assert(subghz.variable_item_list->count == 5);
    assert(strcmp(variable_item_list_get(subghz.variable_item_list, 0)->label, "Frequency") == 0);
    assert(strcmp(variable_item_list_get(subghz.variable_item_list, 0)->text, "433.92") == 0);
    assert(strcmp(variable_item_list_get(subghz.variable_item_list, 1)->label, "Modulation") == 0);
    assert(strcmp(variable_item_list_get(subghz.variable_item_list, 1)->text, "AM650") == 0);
    assert(variable_item_list_get(subghz.variable_item_list, 2)->locked == true);
    assert(variable_item_list_get(subghz.variable_item_list, 3)->locked == true);
    assert(variable_item_list_get(subghz.variable_item_list, 4)->locked == false);

    // 2. Frequency preset stepping (Left/Right): TX-allowed 434.42 MHz updates file & reloads
    g_key_load_calls = 0;
    VariableItem* freq_item = variable_item_list_get(subghz.variable_item_list, 0);
    variable_item_set_current_value_index(freq_item, 2); // 434420000
    freq_item->change_cb(freq_item);
    assert(g_key_load_calls == 1);
    assert(txrx.preset.frequency == 434420000);
    assert(strcmp(freq_item->text, "434.42") == 0);

    // TX-blocked 315.00 MHz does NOT overwrite file, reverts row, and invokes freq error dialog
    g_freq_error_calls = 0;
    g_last_freq_error = SubGhzTxAllowed;
    variable_item_set_current_value_index(freq_item, 0); // 315000000 (blocked)
    freq_item->change_cb(freq_item);
    assert(g_key_load_calls == 1);
    assert(txrx.preset.frequency == 434420000);
    assert(freq_item->current_index == 2);
    assert(strcmp(freq_item->text, "434.42") == 0);
    assert(g_freq_error_calls == 1);
    assert(g_last_freq_error == SubGhzTxBlockedRegion);

    // Unsupported (invalid) frequency in list also reverts row and invokes freq error dialog
    setting.freqs[4] = 500000000;
    setting.freq_count = 5;
    g_freq_error_calls = 0;
    g_last_freq_error = SubGhzTxAllowed;
    variable_item_set_current_value_index(freq_item, 4); // 500000000 (unsupported)
    freq_item->change_cb(freq_item);
    assert(g_key_load_calls == 1);
    assert(txrx.preset.frequency == 434420000);
    assert(freq_item->current_index == 2);
    assert(strcmp(freq_item->text, "434.42") == 0);
    assert(g_freq_error_calls == 1);
    assert(g_last_freq_error == SubGhzTxUnsupported);
    setting.freq_count = 4;

    // 3. Manual frequency entry via OK on Frequency:
    subghz.variable_item_list->enter_cb(subghz.variable_item_list->enter_ctx, 0);
    assert(vd.current_view == SubGhzViewIdNumberInput);
    assert(subghz.number_input->current_number == 434420);

    // Out-of-range frequency -> error popup, file untouched
    subghz.number_input->cb(subghz.number_input->ctx, 500000);
    dispatch_pending_event(&subghz, subghz_scene_signal_settings_on_event);
    assert(vd.current_view == SubGhzViewIdPopup);
    assert(txrx.preset.frequency == 434420000);
    SceneManagerEvent back_ev = {.type = SceneManagerEventTypeBack, .event = 0};
    assert(subghz_scene_signal_settings_on_event(&subghz, back_ev));
    assert(vd.current_view == SubGhzViewIdNumberInput);
    subghz.number_input->cb(subghz.number_input->ctx, 500000);
    dispatch_pending_event(&subghz, subghz_scene_signal_settings_on_event);
    subghz.popup->cb(subghz.popup->ctx);
    assert(vd.current_view == SubGhzViewIdPopup);
    assert(vd.has_event && vd.last_event == SubGhzCustomEventNumberInputRetry);
    dispatch_pending_event(&subghz, subghz_scene_signal_settings_on_event);
    assert(vd.current_view == SubGhzViewIdNumberInput);

    // TX-blocked frequency -> freq error dialog, file untouched
    g_freq_error_calls = 0;
    subghz.number_input->cb(subghz.number_input->ctx, 315000);
    dispatch_pending_event(&subghz, subghz_scene_signal_settings_on_event);
    assert(g_freq_error_calls == 1);
    assert(g_last_freq_error == SubGhzTxBlockedRegion);
    assert(txrx.preset.frequency == 434420000);

    // Valid TX-allowed off-center frequency 433925 kHz -> updates file & reloads
    subghz.number_input->cb(subghz.number_input->ctx, 433925);
    dispatch_pending_event(&subghz, subghz_scene_signal_settings_on_event);
    assert(vd.current_view == SubGhzViewIdVariableItemList);
    assert(txrx.preset.frequency == 433925000);
    assert(strcmp(freq_item->text, "433.925") == 0);
    char* content = read_file_text(sub_path);
    assert(strstr(content, "Frequency: 433925000") != NULL);
    free(content);

    // 4. Modulation switching: standard -> standard -> custom -> custom -> standard
    VariableItem* mod_item = variable_item_list_get(subghz.variable_item_list, 1);

    // AM650 -> AM270
    variable_item_set_current_value_index(mod_item, 0);
    mod_item->change_cb(mod_item);
    assert(strcmp(furi_string_get_cstr(txrx.preset.name), "AM270") == 0);
    content = read_file_text(sub_path);
    assert(strstr(content, "Preset: FuriHalSubGhzPresetOok270Async") != NULL);
    assert(strstr(content, "Custom_preset_data") == NULL);
    free(content);

    // AM270 -> FM95 (custom preset: Custom_preset_module & Custom_preset_data BEFORE Protocol!)
    variable_item_set_current_value_index(mod_item, 5);
    mod_item->change_cb(mod_item);
    assert(strcmp(furi_string_get_cstr(txrx.preset.name), "CUSTOM") == 0);
    content = read_file_text(sub_path);
    char* p_preset = strstr(content, "Preset: FuriHalSubGhzPresetCustom");
    char* p_mod = strstr(content, "Custom_preset_module: CC1101");
    char* p_data = strstr(content, "Custom_preset_data: 02 0D 15 24 00 00 C0 00");
    char* p_proto = strstr(content, "Protocol: Princeton");
    assert(p_preset && p_mod && p_data && p_proto);
    assert(p_preset < p_mod && p_mod < p_data && p_data < p_proto);
    free(content);

    // FM95 -> FM15k (custom -> custom: replaces Custom_preset_data cleanly without duplicates)
    variable_item_set_current_value_index(mod_item, 6);
    mod_item->change_cb(mod_item);
    assert(strcmp(furi_string_get_cstr(txrx.preset.name), "CUSTOM") == 0);
    content = read_file_text(sub_path);
    assert(strstr(content, "Custom_preset_data: 02 0D 15 32 00 00 C5 C0") != NULL);
    assert(strstr(content, "02 0D 15 24") == NULL);
    free(content);

    // FM15k -> FM476 (custom -> standard: removes Custom_preset_module & Custom_preset_data)
    variable_item_set_current_value_index(mod_item, 3);
    mod_item->change_cb(mod_item);
    assert(strcmp(furi_string_get_cstr(txrx.preset.name), "FM476") == 0);
    content = read_file_text(sub_path);
    assert(strstr(content, "Preset: FuriHalSubGhzPreset2FSKDev476Async") != NULL);
    assert(strstr(content, "Custom_preset_module") == NULL);
    assert(strstr(content, "Custom_preset_data") == NULL);
    free(content);

    // 5. Static protocol Edit Button: calls subghz_tx_start, subghz_txrx_stop, AND subghz_save_to_file
    g_tx_start_calls = 0;
    g_txrx_stop_calls = 0;
    g_save_to_file_calls = 0;
    g_rolling_counter_mult = 3;
    subghz.variable_item_list->enter_cb(subghz.variable_item_list->enter_ctx, 4);
    assert(vd.current_view == SubGhzViewIdByteInput);
    assert(subghz.byte_input->bytes != NULL);
    *subghz.byte_input->bytes = 0x7;
    subghz.byte_input->cb(subghz.byte_input->ctx);
    dispatch_pending_event(&subghz, subghz_scene_signal_settings_on_event);
    assert(g_tx_start_calls == 1);
    assert(g_txrx_stop_calls == 1);
    assert(g_save_to_file_calls == 1);
    assert(g_rolling_counter_mult == 3);
    assert(subghz_block_generic_global.new_btn == 0x7);

    // Exit releases all lazy views
    g_released_views_mask = 0;
    subghz_scene_signal_settings_on_exit(&subghz);
    assert(subghz.variable_item_list == NULL);
    assert(subghz.byte_input == NULL);
    assert(subghz.number_input == NULL);
    assert(subghz.popup == NULL);
    assert(g_released_views_mask & (1u << SubGhzViewIdNumberInput));
    assert(g_released_views_mask & (1u << SubGhzViewIdByteInput));
    assert(g_released_views_mask & (1u << SubGhzViewIdPopup));

    // 6. RAW file (neither counter nor button available): opens cleanly without asserting!
    char raw_path[512];
    snprintf(raw_path, sizeof(raw_path), "%s/raw_test.sub", work_dir);
    write_file_text(
        raw_path,
        "Filetype: Flipper SubGhz RAW File\n"
        "Version: 1\n"
        "Frequency: 433920000\n"
        "Preset: FuriHalSubGhzPresetOok650Async\n"
        "Protocol: RAW\n"
        "RAW_Data: 500 -500 500 -500\n");
    furi_string_set_str(subghz.file_path, raw_path);
    subghz.load_type_file = SubGhzLoadTypeFileRaw;
    txrx.preset.frequency = 433920000;
    furi_string_set_str(txrx.preset.name, "AM650");
    // Even if previous global flags were set, RAW must reset them and lock counter/button
    subghz_block_generic_global.cnt_is_available = true;
    subghz_block_generic_global.btn_is_available = true;
    subghz_scene_signal_settings_on_enter(&subghz);
    assert(subghz.variable_item_list->count == 5);
    assert(variable_item_list_get(subghz.variable_item_list, 2)->locked == true);
    assert(variable_item_list_get(subghz.variable_item_list, 3)->locked == true);
    assert(variable_item_list_get(subghz.variable_item_list, 4)->locked == true);
    subghz_scene_signal_settings_on_exit(&subghz);

    cleanup_subghz(&subghz);
    printf("PASS test_signal_settings_full\n");
}

static void test_signal_settings_rollback_and_custom_preset(const char* work_dir) {
    SubGhz subghz;
    SubGhzSetting setting;
    SubGhzTxRx txrx;
    SubGhzLastSettings last_settings;
    ViewDispatcher vd;
    SceneManager sm;
    SubGhzThresholdRssi rssi;
    SubGhzHistory history;
    SubGhzProtocolDecoderBase decoder;
    init_subghz(&subghz, &setting, &txrx, &last_settings, &vd, &sm, &rssi, &history, &decoder);

    char sub_path[512];
    snprintf(sub_path, sizeof(sub_path), "%s/keeloq_custom.sub", work_dir);
    write_file_text(
        sub_path,
        "Filetype: Flipper SubGhz Key File\n"
        "Version: 1\n"
        "Frequency: 433920000\n"
        "Preset: FuriHalSubGhzPresetCustom\n"
        "Custom_preset_module: CC1101\n"
        "Custom_preset_data: 02 0D 15 24 00 00 C0 00\n"
        "Protocol: KeeLoq\n"
        "Bit: 64\n"
        "Key: 00 00 00 00 00 12 34 56\n"
        "CounterMode: 2\n");
    furi_string_set_str(subghz.file_path, sub_path);
    // Simulate loaded custom preset not listed in SubGhzSetting
    furi_string_set_str(txrx.preset.name, "CUSTOM");
    txrx.preset.frequency = 433920000;
    g_deserialize_sets_counter = true;
    g_deserialize_sets_button = false;

    subghz_scene_signal_settings_on_enter(&subghz);
    VariableItem* freq_item = variable_item_list_get(subghz.variable_item_list, 0);
    VariableItem* mod_item = variable_item_list_get(subghz.variable_item_list, 1);
    VariableItem* cm_item = variable_item_list_get(subghz.variable_item_list, 2);

    // 1. Custom preset displays "Custom" instead of "AM270"
    assert(strcmp(mod_item->text, "Custom") == 0);
    assert(cm_item->locked == false);
    assert(cm_item->current_index == 2);
    assert(strcmp(cm_item->text, "Mode 2") == 0);

    // 2. Modulation save failure from "Custom" reverts back to "Custom" and shows save-error popup
    g_fail_file_open = true;
    variable_item_set_current_value_index(mod_item, 1); // AM650
    mod_item->change_cb(mod_item);
    assert(mod_item->current_index == 0);
    assert(strcmp(mod_item->text, "Custom") == 0);
    assert(vd.current_view == SubGhzViewIdPopup);
    assert(strcmp(subghz.popup->header, "Save failed!") == 0);

    // Back from save-error popup returns to VariableItemList
    SceneManagerEvent back_ev = {.type = SceneManagerEventTypeBack, .event = 0};
    assert(subghz_scene_signal_settings_on_event(&subghz, back_ev));
    assert(vd.current_view == SubGhzViewIdVariableItemList);
    g_fail_file_open = false;

    // 3. Modulation save success from "Custom" -> "AM650"
    variable_item_set_current_value_index(mod_item, 1); // AM650
    mod_item->change_cb(mod_item);
    assert(mod_item->current_index == 1);
    assert(strcmp(mod_item->text, "AM650") == 0);
    assert(vd.current_view == SubGhzViewIdVariableItemList);

    // 4. Modulation reload failure from "AM650" -> "FM238" reverts to "AM650" + popup
    g_force_key_load_fail = true;
    variable_item_set_current_value_index(mod_item, 2); // FM238
    mod_item->change_cb(mod_item);
    assert(mod_item->current_index == 1);
    assert(strcmp(mod_item->text, "AM650") == 0);
    assert(vd.current_view == SubGhzViewIdPopup);
    // Timeout closes save-error popup and returns to VariableItemList
    subghz.popup->cb(subghz.popup->ctx);
    assert(vd.has_event && vd.last_event == SubGhzCustomEventSignalSettingsSaveErrorDone);
    dispatch_pending_event(&subghz, subghz_scene_signal_settings_on_event);
    assert(vd.current_view == SubGhzViewIdVariableItemList);
    g_force_key_load_fail = false;

    // Restore file preset back to AM650 since reload-only test wrote FM238
    variable_item_set_current_value_index(mod_item, 1);
    mod_item->change_cb(mod_item);
    assert(strcmp(mod_item->text, "AM650") == 0);

    // 5. Frequency list change save failure reverts index & text + shows popup
    g_fail_file_open = true;
    variable_item_set_current_value_index(freq_item, 2); // 434.42
    freq_item->change_cb(freq_item);
    assert(freq_item->current_index == 1);
    assert(strcmp(freq_item->text, "433.92") == 0);
    assert(vd.current_view == SubGhzViewIdPopup);
    assert(subghz_scene_signal_settings_on_event(&subghz, back_ev));
    assert(vd.current_view == SubGhzViewIdVariableItemList);

    // 6. Manual NumberInput frequency save failure reverts row & popup Back/timeout returns to List (NOT NumberInput!)
    subghz.variable_item_list->enter_cb(subghz.variable_item_list->enter_ctx, 0);
    assert(vd.current_view == SubGhzViewIdNumberInput);
    subghz.number_input->cb(subghz.number_input->ctx, 434420);
    dispatch_pending_event(&subghz, subghz_scene_signal_settings_on_event);
    assert(freq_item->current_index == 1);
    assert(strcmp(freq_item->text, "433.92") == 0);
    assert(vd.current_view == SubGhzViewIdPopup);
    assert(strcmp(subghz.popup->header, "Save failed!") == 0);
    // Back returns to VariableItemList, NOT NumberInput
    assert(subghz_scene_signal_settings_on_event(&subghz, back_ev));
    assert(vd.current_view == SubGhzViewIdVariableItemList);

    // Also test popup timeout after manual frequency save failure
    subghz.variable_item_list->enter_cb(subghz.variable_item_list->enter_ctx, 0);
    assert(vd.current_view == SubGhzViewIdNumberInput);
    subghz.number_input->cb(subghz.number_input->ctx, 434420);
    dispatch_pending_event(&subghz, subghz_scene_signal_settings_on_event);
    assert(vd.current_view == SubGhzViewIdPopup);
    subghz.popup->cb(subghz.popup->ctx);
    dispatch_pending_event(&subghz, subghz_scene_signal_settings_on_event);
    assert(vd.current_view == SubGhzViewIdVariableItemList);
    g_fail_file_open = false;

    // 7. Counter Mode save failure reverts counter_mode, index, and label + shows popup
    g_fail_file_open = true;
    variable_item_set_current_value_index(cm_item, 5); // Mode 5
    cm_item->change_cb(cm_item);
    assert(cm_item->current_index == 2);
    assert(strcmp(cm_item->text, "Mode 2") == 0);
    assert(vd.current_view == SubGhzViewIdPopup);
    assert(subghz_scene_signal_settings_on_event(&subghz, back_ev));
    assert(vd.current_view == SubGhzViewIdVariableItemList);
    g_fail_file_open = false;

    // Counter Mode reload failure also reverts to Mode 2
    g_force_key_load_fail = true;
    variable_item_set_current_value_index(cm_item, 4); // Mode 4
    cm_item->change_cb(cm_item);
    assert(cm_item->current_index == 2);
    assert(strcmp(cm_item->text, "Mode 2") == 0);
    assert(vd.current_view == SubGhzViewIdPopup);
    assert(subghz_scene_signal_settings_on_event(&subghz, back_ev));
    assert(vd.current_view == SubGhzViewIdVariableItemList);
    g_force_key_load_fail = false;

    // Counter Mode save success commits Mode 3 to file and UI
    variable_item_set_current_value_index(cm_item, 3); // Mode 3
    cm_item->change_cb(cm_item);
    assert(cm_item->current_index == 3);
    assert(strcmp(cm_item->text, "Mode 3") == 0);
    assert(vd.current_view == SubGhzViewIdVariableItemList);
    char* content = read_file_text(sub_path);
    assert(strstr(content, "CounterMode: 3") != NULL);
    free(content);

    subghz_scene_signal_settings_on_exit(&subghz);
    cleanup_subghz(&subghz);
    printf("PASS test_signal_settings_rollback_and_custom_preset\n");
}

static bool submenu_has_label(const Submenu* submenu, const char* label) {
    for(size_t i = 0; i < submenu->count; i++) {
        if(strcmp(submenu->items[i].label, label) == 0) return true;
    }
    return false;
}

static void test_saved_menu_hides_compare_for_raw(void) {
    SubGhz subghz;
    SubGhzSetting setting;
    SubGhzTxRx txrx;
    SubGhzLastSettings last_settings;
    ViewDispatcher vd;
    SceneManager sm;
    SubGhzThresholdRssi rssi;
    SubGhzHistory history;
    SubGhzProtocolDecoderBase decoder;
    Submenu submenu;
    memset(&submenu, 0, sizeof(submenu));
    init_subghz(&subghz, &setting, &txrx, &last_settings, &vd, &sm, &rssi, &history, &decoder);
    subghz.submenu = &submenu;

    // Decoded / BinRAW file shows "Compare with..."
    subghz.load_type_file = SubGhzLoadTypeFileKey;
    subghz_scene_saved_menu_on_enter(&subghz);
    assert(submenu_has_label(&submenu, "Compare with..."));
    subghz_scene_saved_menu_on_exit(&subghz);

    // RAW file hides "Compare with..."
    subghz.load_type_file = SubGhzLoadTypeFileRaw;
    subghz_scene_saved_menu_on_enter(&subghz);
    assert(!submenu_has_label(&submenu, "Compare with..."));
    assert(submenu_has_label(&submenu, "Emulate"));
    assert(submenu_has_label(&submenu, "Signal Settings"));
    subghz_scene_saved_menu_on_exit(&subghz);

    cleanup_subghz(&subghz);
    printf("PASS test_saved_menu_hides_compare_for_raw\n");
}

int main(int argc, char** argv) {
    assert(argc >= 2);
    snprintf(g_work_dir, sizeof(g_work_dir), "%s", argv[1]);
    test_receiver_config_manual_frequency();
    test_signal_settings_full(argv[1]);
    test_signal_settings_rollback_and_custom_preset(argv[1]);
    test_saved_menu_hides_compare_for_raw();
    printf("ALL subghz_signal_settings tests passed!\n");
    return 0;
}
