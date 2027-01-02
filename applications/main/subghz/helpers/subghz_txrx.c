#include "subghz_txrx_i.h" // IWYU pragma: keep

#include <lib/subghz/protocols/protocol_items.h>
#include <applications/drivers/subghz/cc1101_ext/cc1101_ext_interconnect.h>
#include <lib/subghz/devices/cc1101_int/cc1101_int_interconnect.h>
#include <lib/subghz/blocks/custom_btn.h>
#include <lib/subghz/subghz_keystore_i.h>
#include <storage/storage.h>

#include <power/power_service/power.h>

#include "subghz_plugins.h"

#define TAG "SubGhzTxRx"

static void subghz_txrx_radio_device_power_on(SubGhzTxRx* instance) {
    UNUSED(instance);
    Power* power = furi_record_open(RECORD_POWER);
    power_enable_otg(power, true);
    furi_record_close(RECORD_POWER);
}

static void subghz_txrx_radio_device_power_off(SubGhzTxRx* instance) {
    UNUSED(instance);
    Power* power = furi_record_open(RECORD_POWER);
    power_enable_otg(power, false);
    furi_record_close(RECORD_POWER);
}

// Protocol plugins. The receiver holds one decoder per protocol, and those decoders run code that
// lives in the plugins, so the receiver always goes first when the set of plugins changes, and is
// allocated again afterwards from the new registry.
static void subghz_txrx_receiver_free_for_plugins(SubGhzTxRx* instance) {
    instance->decoder_result = NULL;
    if(instance->receiver) {
        subghz_receiver_free(instance->receiver);
        instance->receiver = NULL;
    }
}

static void subghz_txrx_receiver_alloc_with_plugins(SubGhzTxRx* instance) {
    subghz_environment_set_protocol_registry(
        instance->environment, subghz_plugins_get_registry(instance->plugins));
    instance->receiver = subghz_receiver_alloc_init(instance->environment);
    subghz_worker_set_context(instance->worker, instance->receiver);
    if(instance->receiver_filter_set) {
        subghz_receiver_set_filter(instance->receiver, instance->receiver_filter);
    }
    if(instance->receiver_ignore_filter_set) {
        subghz_receiver_set_ignore_filter(instance->receiver, instance->receiver_ignore_filter);
    }
    if(instance->rx_callback) {
        subghz_receiver_set_rx_callback(
            instance->receiver, instance->rx_callback, instance->rx_callback_context);
    }
}

static void subghz_txrx_ensure_protocol(SubGhzTxRx* instance, const char* name);
static bool subghz_txrx_find_decoder(SubGhzTxRx* instance, const char* name);

static bool subghz_txrx_plugins_can_change(SubGhzTxRx* instance) {
    return instance->plugins && instance->txrx_state != SubGhzTxRxStateRx &&
           instance->txrx_state != SubGhzTxRxStateTx;
}

#ifndef SUBGHZ_ADD_MANUALLY
static void subghz_txrx_plugins_select(SubGhzTxRx* instance) {
    subghz_txrx_receiver_free_for_plugins(instance);
    // The KeeLoq manufacturer keys come before the bundles: they are not read once memory is
    // short, and a KeeLoq remote without its manufacturer cannot be used for much
    subghz_keystore_get_data(subghz_environment_get_keystore(instance->environment));
    subghz_plugins_select(
        instance->plugins,
        subghz_plugins_modulation_for_preset(furi_string_get_cstr(instance->preset->name)));
    subghz_txrx_receiver_alloc_with_plugins(instance);
}

/** Load the plugins for the modulation of the current preset, unload the others. */
static void subghz_txrx_plugins_follow_preset(SubGhzTxRx* instance) {
    if(!instance->plugins_follow_preset || !subghz_txrx_plugins_can_change(instance)) return;
    if(subghz_plugins_is_selected(
           instance->plugins,
           subghz_plugins_modulation_for_preset(furi_string_get_cstr(instance->preset->name)))) {
        return;
    }
    subghz_txrx_plugins_select(instance);
}

void subghz_txrx_plugins_load(SubGhzTxRx* instance) {
    furi_assert(instance);
    instance->plugins_follow_preset = true;
    if(subghz_txrx_plugins_can_change(instance)) subghz_plugins_unpin(instance->plugins);
    subghz_txrx_plugins_follow_preset(instance);
}

void subghz_txrx_plugins_unload(SubGhzTxRx* instance) {
    furi_assert(instance);
    instance->plugins_follow_preset = false;
    if(!subghz_txrx_plugins_can_change(instance)) return;
    if(subghz_plugins_loaded_count(instance->plugins) == 0) return;
    // Allocated again when it is needed
    subghz_txrx_receiver_free_for_plugins(instance);
    subghz_worker_set_context(instance->worker, NULL);
    subghz_plugins_unload_all(instance->plugins);
}

size_t subghz_txrx_plugins_get_bundle_count(SubGhzTxRx* instance) {
    furi_assert(instance);
    UNUSED(instance);
    return subghz_plugins_bundle_count();
}

const char* subghz_txrx_plugins_get_bundle_id(SubGhzTxRx* instance, size_t index) {
    furi_assert(instance);
    UNUSED(instance);
    return subghz_plugins_get_bundle_id(index);
}

SubGhzProtocolFlag subghz_txrx_plugins_get_bundle_modulation(SubGhzTxRx* instance, size_t index) {
    furi_assert(instance);
    UNUSED(instance);
    return subghz_plugins_get_bundle_modulation(index);
}

bool subghz_txrx_plugins_is_bundle_disabled(SubGhzTxRx* instance, size_t index) {
    furi_assert(instance);
    return instance->plugins ? subghz_plugins_is_bundle_disabled(instance->plugins, index) : false;
}

SubGhzPluginStatus subghz_txrx_plugins_get_bundle_status(SubGhzTxRx* instance, size_t index) {
    furi_assert(instance);
    return instance->plugins ? subghz_plugins_get_bundle_status(instance->plugins, index) :
                               SubGhzPluginStatusIdle;
}

size_t subghz_txrx_plugins_get_loaded_count(SubGhzTxRx* instance) {
    furi_assert(instance);
    return instance->plugins ? subghz_plugins_loaded_count(instance->plugins) : 0;
}

size_t subghz_txrx_plugins_get_skipped_count(SubGhzTxRx* instance) {
    furi_assert(instance);
    return instance->plugins ? subghz_plugins_skipped_count(instance->plugins) : 0;
}

void subghz_txrx_plugins_get_summary(SubGhzTxRx* instance, char* text, size_t size) {
    furi_assert(instance);
    const size_t total = subghz_plugins_bundle_count();
    const size_t loaded = subghz_txrx_plugins_get_loaded_count(instance);
    const size_t skipped = subghz_txrx_plugins_get_skipped_count(instance);
    if(skipped > 0) {
        snprintf(text, size, "!%zu skip", skipped);
    } else if(loaded > 0) {
        snprintf(text, size, "%zu/%zu", loaded, total);
    } else {
        size_t enabled = total;
        for(size_t i = 0; i < total; i++) {
            if(subghz_txrx_plugins_is_bundle_disabled(instance, i)) enabled--;
        }
        snprintf(text, size, "%zu on", enabled);
    }
}

uint32_t subghz_txrx_plugins_get_disabled_mask(SubGhzTxRx* instance) {
    furi_assert(instance);
    return instance->plugins ? subghz_plugins_get_disabled_mask(instance->plugins) : 0;
}

void subghz_txrx_plugins_set_bundle_disabled_deferred(
    SubGhzTxRx* instance,
    size_t index,
    bool disabled) {
    furi_assert(instance);
    if(!instance->plugins) return;
    subghz_plugins_set_bundle_disabled(instance->plugins, index, disabled);
}

bool subghz_txrx_plugins_commit_disabled(SubGhzTxRx* instance, uint32_t initial_disabled_mask) {
    furi_assert(instance);
    if(!instance->plugins) return false;

    uint32_t current_mask = subghz_plugins_get_disabled_mask(instance->plugins);
    uint32_t changed_mask = initial_disabled_mask ^ current_mask;
    if(changed_mask == 0) return true;

    subghz_plugins_apply_disabled_changes(instance->plugins, changed_mask);
    bool saved = subghz_plugins_save_disabled(instance->plugins);

    SubGhzPluginsModulation modulation =
        subghz_plugins_modulation_for_preset(furi_string_get_cstr(instance->preset->name));
    const SubGhzProtocolFlag wanted_flag =
        modulation == SubGhzPluginsModulationFM ? SubGhzProtocolFlag_FM : SubGhzProtocolFlag_AM;

    bool needs_reload = false;
    size_t count = subghz_plugins_bundle_count();
    for(size_t i = 0; i < count; i++) {
        if((changed_mask & (UINT32_C(1) << i)) == 0) continue;
        bool matches_active_mod = (subghz_plugins_get_bundle_modulation(i) & wanted_flag) != 0;
        bool is_loaded = subghz_plugins_get_bundle_status(instance->plugins, i) ==
                         SubGhzPluginStatusLoaded;
        if(matches_active_mod || is_loaded) {
            needs_reload = true;
            break;
        }
    }

    if(needs_reload) {
        subghz_txrx_plugins_reload(instance);
    }

    return saved;
}

bool subghz_txrx_plugins_reload(SubGhzTxRx* instance) {
    furi_assert(instance);
    if(!instance->plugins) return false;
    if(!instance->plugins_follow_preset || !subghz_txrx_plugins_can_change(instance)) {
        // When receiving starts
        subghz_plugins_invalidate(instance->plugins);
        return false;
    }
    subghz_txrx_plugins_select(instance);
    return true;
}

bool subghz_txrx_plugins_set_bundle_disabled(SubGhzTxRx* instance, size_t index, bool disabled) {
    furi_assert(instance);
    if(!instance->plugins) return false;
    uint32_t before = subghz_plugins_get_disabled_mask(instance->plugins);
    subghz_plugins_set_bundle_disabled(instance->plugins, index, disabled);
    uint32_t after = subghz_plugins_get_disabled_mask(instance->plugins);
    subghz_plugins_apply_disabled_changes(instance->plugins, before ^ after);
    bool saved = subghz_plugins_save_disabled(instance->plugins);
    subghz_txrx_plugins_reload(instance);
    return saved;
}
#else
static void subghz_txrx_plugins_follow_preset(SubGhzTxRx* instance) {
    UNUSED(instance);
}
#endif

SubGhzTxRx* subghz_txrx_alloc(void) {
    SubGhzTxRx* instance = calloc(1, sizeof(SubGhzTxRx));
    instance->setting = subghz_setting_alloc();
    subghz_setting_load(instance->setting, EXT_PATH("subghz/assets/setting_user"));

    instance->preset = malloc(sizeof(SubGhzRadioPreset));
    instance->preset->name = furi_string_alloc();
    subghz_txrx_set_default_preset(instance, 0);

    instance->txrx_state = SubGhzTxRxStateSleep;

    subghz_txrx_hopper_set_state(instance, SubGhzHopperStateOFF);
    subghz_txrx_speaker_set_state(instance, SubGhzSpeakerStateDisable);
    subghz_txrx_set_debug_pin_state(instance, false);

    instance->worker = subghz_worker_alloc();
    instance->fff_data = flipper_format_string_alloc();

    instance->environment = subghz_environment_alloc();
    // The keystores take about 9 KB of RAM: read them when a decoder first needs them
    Storage* storage = furi_record_open(RECORD_STORAGE);
    instance->is_database_loaded = storage_file_exists(storage, SUBGHZ_KEYSTORE_DIR_NAME);
    furi_record_close(RECORD_STORAGE);
    SubGhzKeystore* keystore = subghz_environment_get_keystore(instance->environment);
    keystore->lazy_files[0] = SUBGHZ_KEYSTORE_DIR_NAME;
    keystore->lazy_files[1] = SUBGHZ_KEYSTORE_DIR_USER_NAME;
    subghz_environment_set_alutech_at_4n_rainbow_table_file_name(
        instance->environment, SUBGHZ_ALUTECH_AT_4N_DIR_NAME);
    subghz_environment_set_nice_flor_s_rainbow_table_file_name(
        instance->environment, SUBGHZ_NICE_FLOR_S_DIR_NAME);
    instance->rx_callback = NULL;
    instance->rx_callback_context = NULL;
    instance->receiver_filter_set = false;
    instance->receiver_ignore_filter_set = false;
#ifndef SUBGHZ_ADD_MANUALLY
    // Initialize radio device registry before loading protocol plugins so external
    // radio plugin RAM is already reflected in heap headroom checks.
    subghz_devices_init();
    instance->radio_device_type = SubGhzRadioDeviceTypeInternal;
    instance->radio_device_type =
        subghz_txrx_radio_device_set(instance, SubGhzRadioDeviceTypeExternalCC1101);
#endif
    // Firmware protocols plus the plugins (deferred until preset is resolved, or on demand)
    instance->plugins = subghz_plugins_alloc(&subghz_protocol_registry);
    subghz_environment_set_protocol_registry(
        instance->environment, subghz_plugins_get_registry(instance->plugins));
    instance->receiver = NULL;

    subghz_worker_set_overrun_callback(
        instance->worker, (SubGhzWorkerOverrunCallback)subghz_receiver_reset);
    subghz_worker_set_pair_callback(
        instance->worker, (SubGhzWorkerPairCallback)subghz_receiver_decode);
    subghz_worker_set_context(instance->worker, NULL);

    return instance;
}

void subghz_txrx_free(SubGhzTxRx* instance) {
    furi_assert(instance);

#ifndef SUBGHZ_ADD_MANUALLY
    if(instance->radio_device_type != SubGhzRadioDeviceTypeInternal) {
        subghz_txrx_radio_device_power_off(instance);
        subghz_devices_end(instance->radio_device);
    }

    subghz_devices_deinit();
#endif

    subghz_worker_free(instance->worker);
    if(instance->receiver) {
        subghz_receiver_free(instance->receiver);
    }
    subghz_environment_free(instance->environment);
    // After the receiver: its decoders run plugin code
    subghz_plugins_free(instance->plugins);
    flipper_format_free(instance->fff_data);
    furi_string_free(instance->preset->name);
    subghz_setting_free(instance->setting);

    free(instance->preset);
    free(instance);
}

bool subghz_txrx_is_database_loaded(SubGhzTxRx* instance) {
    furi_assert(instance);
    return instance->is_database_loaded;
}

void subghz_txrx_set_preset(
    SubGhzTxRx* instance,
    const char* preset_name,
    uint32_t frequency,
    float latitude,
    float longitude,
    uint8_t* preset_data,
    size_t preset_data_size) {
    furi_assert(instance);
    furi_string_set(instance->preset->name, preset_name);

    SubGhzRadioPreset* preset = instance->preset;
    preset->frequency = frequency;
    preset->latitude = latitude;
    preset->longitude = longitude;
    preset->data = preset_data;
    preset->data_size = preset_data_size;
}

uint8_t*
    subghz_txrx_set_tx_power(uint8_t* preset_data, size_t preset_data_size, uint8_t tx_power) {
#define PRESET_POWER_OFFSET_FM 8
#define PRESET_POWER_OFFSET_AM 7
#define TX_PATABLE_OFFSET_AM   8
#define TX_PATABLE_COUNT       17

    //I had to skip the +10dBM and -6dBm Values, use only ones AM/FM have in common.
    //Highest Value is 12dBm for AM, 10 for FM. So Menu needs to reflect that.
    static const uint8_t tx_pa_table[TX_PATABLE_COUNT] = {
        0,
        0xC0, //12dBm
        0xCD, //7dBm
        0x86, //5dBm
        0x50, //0dBm
        0x26, // -10dBm
        0x1D, // -15dBm
        0x17, //-20dBm
        0x03, //-30dBm
        0xC0, // 10dBm
        0xC8, //7dBm
        0x84, //5dBm
        0x60, //0dBm
        0x34, //-10dBm
        0x1D, //-15dBm
        0x0E, // -20dBm
        0x12, //-30dBm
    };

    //Grab the AM and FM byte now, so we can do proper checks.
    uint8_t fm_byte = preset_data[preset_data_size - PRESET_POWER_OFFSET_FM];
    uint8_t am_byte = preset_data[preset_data_size - PRESET_POWER_OFFSET_AM];

    //Set the TX Power Here in the CC1101 register...

    //If we have both bytes 1st bytes set or none, this isnt a preset we can deal with here.
    if(fm_byte && !am_byte) {
        //Use FM Table
        if(tx_power) {
            preset_data[preset_data_size - PRESET_POWER_OFFSET_FM] =
                tx_pa_table[TX_PATABLE_OFFSET_AM + tx_power];
        } else {
            preset_data[preset_data_size - PRESET_POWER_OFFSET_FM] =
                tx_pa_table[1]; //Max Power 0xC0 10dBm
        }
    } else if(am_byte && !fm_byte) {
        //Use AM Table
        if(tx_power) {
            preset_data[preset_data_size - PRESET_POWER_OFFSET_AM] = tx_pa_table[tx_power];
        } else {
            preset_data[preset_data_size - PRESET_POWER_OFFSET_AM] =
                tx_pa_table[1]; //Max Power 0xC0 12dBm
        }
    }

    //Pass back the preset_so we can call one liners.
    return preset_data;
}

const char* subghz_txrx_get_preset_name(SubGhzTxRx* instance, const char* preset) {
    UNUSED(instance);
    const char* preset_name = "";
    if(!strcmp(preset, "FuriHalSubGhzPresetOok270Async")) {
        preset_name = "AM270";
    } else if(!strcmp(preset, "FuriHalSubGhzPresetOok650Async")) {
        preset_name = "AM650";
    } else if(!strcmp(preset, "FuriHalSubGhzPreset2FSKDev238Async")) {
        preset_name = "FM238";
    } else if(!strcmp(preset, "FuriHalSubGhzPreset2FSKDev12KAsync")) {
        preset_name = "FM12K";
    } else if(!strcmp(preset, "FuriHalSubGhzPreset2FSKDev476Async")) {
        preset_name = "FM476";
    } else if(!strcmp(preset, "FuriHalSubGhzPresetCustom")) {
        preset_name = "CUSTOM";
    } else {
        FURI_LOG_E(TAG, "Unknown preset");
    }
    return preset_name;
}

const char* subghz_txrx_get_preset_name_long(SubGhzTxRx* instance, const char* preset_name) {
    UNUSED(instance);
    if(!strcmp(preset_name, "AM270")) {
        return "FuriHalSubGhzPresetOok270Async";
    } else if(!strcmp(preset_name, "AM650")) {
        return "FuriHalSubGhzPresetOok650Async";
    } else if(!strcmp(preset_name, "FM238")) {
        return "FuriHalSubGhzPreset2FSKDev238Async";
    } else if(!strcmp(preset_name, "FM12K")) {
        return "FuriHalSubGhzPreset2FSKDev12KAsync";
    } else if(!strcmp(preset_name, "FM476")) {
        return "FuriHalSubGhzPreset2FSKDev476Async";
    } else {
        return "FuriHalSubGhzPresetCustom";
    }
}

SubGhzRadioPreset subghz_txrx_get_preset(SubGhzTxRx* instance) {
    furi_assert(instance);
    return *instance->preset;
}

void subghz_txrx_get_frequency_and_modulation(
    SubGhzTxRx* instance,
    FuriString* frequency,
    FuriString* modulation,
    bool long_name) {
    furi_assert(instance);
    SubGhzRadioPreset* preset = instance->preset;
    if(frequency != NULL) {
        furi_string_printf(
            frequency,
            "%03ld.%02ld",
            preset->frequency / 1000000 % 1000,
            preset->frequency / 10000 % 100);
    }
    if(modulation != NULL) {
        if(long_name) {
            furi_string_printf(modulation, "%s", furi_string_get_cstr(preset->name));
        } else {
            furi_string_printf(modulation, "%.2s", furi_string_get_cstr(preset->name));
        }
    }
}

float subghz_txrx_get_latitude(SubGhzTxRx* instance) {
    furi_assert(instance);
    return instance->preset->latitude;
}

float subghz_txrx_get_longitude(SubGhzTxRx* instance) {
    furi_assert(instance);
    return instance->preset->longitude;
}

static void subghz_txrx_begin(SubGhzTxRx* instance, uint8_t* preset_data) {
    furi_assert(instance);
    subghz_devices_reset(instance->radio_device);
    subghz_devices_idle(instance->radio_device);
    subghz_devices_load_preset(instance->radio_device, FuriHalSubGhzPresetCustom, preset_data);
    instance->txrx_state = SubGhzTxRxStateIDLE;
}

static uint32_t subghz_txrx_rx(SubGhzTxRx* instance, uint32_t frequency) {
    furi_assert(instance);
    furi_assert(
        instance->txrx_state != SubGhzTxRxStateRx && instance->txrx_state != SubGhzTxRxStateSleep);

    subghz_devices_idle(instance->radio_device);

    uint32_t value = subghz_devices_set_frequency(instance->radio_device, frequency);
    subghz_devices_flush_rx(instance->radio_device);
    subghz_txrx_speaker_on(instance);

    subghz_devices_start_async_rx(
        instance->radio_device, subghz_worker_rx_callback, instance->worker);
    subghz_worker_start(instance->worker);
    instance->txrx_state = SubGhzTxRxStateRx;
    return value;
}

static void subghz_txrx_idle(SubGhzTxRx* instance) {
    furi_assert(instance);
    if(instance->txrx_state != SubGhzTxRxStateSleep) {
        subghz_devices_idle(instance->radio_device);
        subghz_txrx_speaker_off(instance);
        instance->txrx_state = SubGhzTxRxStateIDLE;
    }
}

static void subghz_txrx_rx_end(SubGhzTxRx* instance) {
    furi_assert(instance);
    furi_assert(instance->txrx_state == SubGhzTxRxStateRx);

    if(subghz_worker_is_running(instance->worker)) {
        subghz_worker_stop(instance->worker);
        subghz_devices_stop_async_rx(instance->radio_device);
    }
    subghz_devices_idle(instance->radio_device);
    subghz_txrx_speaker_off(instance);
    instance->txrx_state = SubGhzTxRxStateIDLE;
}

void subghz_txrx_sleep(SubGhzTxRx* instance) {
    furi_assert(instance);
    subghz_devices_sleep(instance->radio_device);
    instance->txrx_state = SubGhzTxRxStateSleep;
}

static bool subghz_txrx_tx(SubGhzTxRx* instance, uint32_t frequency) {
    furi_assert(instance);
    furi_assert(instance->txrx_state != SubGhzTxRxStateSleep);

    subghz_devices_idle(instance->radio_device);
    subghz_devices_set_frequency(instance->radio_device, frequency);

    bool ret = subghz_devices_set_tx(instance->radio_device);
    if(ret) {
        subghz_txrx_speaker_on(instance);
        instance->txrx_state = SubGhzTxRxStateTx;
    }

    return ret;
}

// What sending needs besides the upload: the encoder itself, the radio's buffer, file and text
#define SUBGHZ_TXRX_TX_HEAP_RESERVE (3 * 1024)

// An encoder allocates its whole upload at once, and a failed malloc stops the Flipper
static bool subghz_txrx_tx_has_memory(const char* protocol_name) {
    static const struct {
        const char* name;
        uint16_t upload; // in LevelDuration
    } large[] = {
        {SUBGHZ_PROTOCOL_BIN_RAW_NAME, 2560 + 128}, // and 512 bytes of data
        {SUBGHZ_PROTOCOL_NICE_FLOR_S_NAME, 2400},
        {SUBGHZ_PROTOCOL_HORMANN_HSM_NAME, 1850},
        {SUBGHZ_PROTOCOL_CAME_TWEE_NAME, 1536},
    };
    size_t upload = 1100; // KeeLoq, the largest of the others
    for(size_t i = 0; i < COUNT_OF(large); i++) {
        if(strcmp(large[i].name, protocol_name) == 0) upload = large[i].upload;
    }

    const size_t needed = upload * sizeof(LevelDuration);
    const size_t free_heap = memmgr_get_free_heap();
    const size_t max_block = memmgr_heap_get_max_free_block();
    if(free_heap >= needed + SUBGHZ_TXRX_TX_HEAP_RESERVE && max_block >= needed) return true;
    FURI_LOG_E(
        TAG, "No memory to send: %zu free (max block %zu), %zu needed", free_heap, max_block, needed);
    return false;
}

SubGhzTxRxStartTxState subghz_txrx_tx_start(SubGhzTxRx* instance, FlipperFormat* flipper_format) {
    furi_assert(instance);
    furi_assert(flipper_format);

    subghz_txrx_stop(instance);

    SubGhzTxRxStartTxState ret = SubGhzTxRxStartTxStateErrorParserOthers;
    FuriString* temp_str = furi_string_alloc();
    do {
        if(!flipper_format_rewind(flipper_format)) {
            FURI_LOG_E(TAG, "Rewind error");
            break;
        }
        if(!flipper_format_read_string(flipper_format, "Protocol", temp_str)) {
            FURI_LOG_E(TAG, "Missing Protocol");
            break;
        }
        ret = SubGhzTxRxStartTxStateOk;

        // The protocol's bundle may be unloaded by now
        if(subghz_plugins_protocol_needs_load(instance->plugins, furi_string_get_cstr(temp_str))) {
            subghz_txrx_ensure_protocol(instance, furi_string_get_cstr(temp_str));
            subghz_txrx_find_decoder(instance, furi_string_get_cstr(temp_str));
        }

        if(!subghz_txrx_tx_has_memory(furi_string_get_cstr(temp_str))) {
            ret = SubGhzTxRxStartTxStateErrorMemory;
            break;
        }

        SubGhzRadioPreset* preset = instance->preset;
        instance->transmitter =
            subghz_transmitter_alloc_init(instance->environment, furi_string_get_cstr(temp_str));

        if(instance->transmitter) {
            if(subghz_transmitter_deserialize(instance->transmitter, flipper_format) ==
               SubGhzProtocolStatusOk) {
                if(strcmp(furi_string_get_cstr(preset->name), "") != 0) {
                    subghz_txrx_begin(
                        instance,
                        subghz_setting_get_preset_data_by_name(
                            instance->setting, furi_string_get_cstr(preset->name)));
                    if(preset->frequency) {
                        if(!subghz_txrx_tx(instance, preset->frequency)) {
                            FURI_LOG_E(TAG, "Only Rx");
                            ret = SubGhzTxRxStartTxStateErrorOnlyRx;
                        }
                    } else {
                        ret = SubGhzTxRxStartTxStateErrorParserOthers;
                    }

                } else {
                    FURI_LOG_E(
                        TAG, "Unknown name preset \" %s \"", furi_string_get_cstr(preset->name));
                    ret = SubGhzTxRxStartTxStateErrorParserOthers;
                }

                if(ret == SubGhzTxRxStartTxStateOk) {
                    //Start TX
                    subghz_devices_start_async_tx(
                        instance->radio_device, subghz_transmitter_yield, instance->transmitter);
                }
            } else {
                ret = SubGhzTxRxStartTxStateErrorParserOthers;
            }
        } else {
            ret = SubGhzTxRxStartTxStateErrorParserOthers;
        }
        if(ret != SubGhzTxRxStartTxStateOk) {
            if(instance->transmitter) subghz_transmitter_free(instance->transmitter);
            if(instance->txrx_state != SubGhzTxRxStateIDLE) {
                subghz_txrx_idle(instance);
            }
        }

    } while(false);
    furi_string_free(temp_str);
    return ret;
}

void subghz_txrx_rx_start(SubGhzTxRx* instance) {
    furi_assert(instance);
    subghz_txrx_stop(instance);
    // Picks up a preset that was set while receiving
    subghz_txrx_plugins_follow_preset(instance);
    if(!instance->receiver) {
        subghz_txrx_receiver_alloc_with_plugins(instance);
    }
    subghz_txrx_begin(
        instance,
        subghz_setting_get_preset_data_by_name(
            subghz_txrx_get_setting(instance), furi_string_get_cstr(instance->preset->name)));
    subghz_txrx_rx(instance, instance->preset->frequency);
}

void subghz_txrx_set_need_save_callback(
    SubGhzTxRx* instance,
    SubGhzTxRxNeedSaveCallback callback,
    void* context) {
    furi_assert(instance);
    instance->need_save_callback = callback;
    instance->need_save_context = context;
}

static void subghz_txrx_tx_stop(SubGhzTxRx* instance) {
    furi_assert(instance);
    furi_assert(instance->txrx_state == SubGhzTxRxStateTx);
    //Stop TX
    subghz_devices_stop_async_tx(instance->radio_device);
    subghz_transmitter_stop(instance->transmitter);
    subghz_transmitter_free(instance->transmitter);

    //if protocol dynamic then we save the last upload
    if(instance->decoder_result &&
       instance->decoder_result->protocol->type == SubGhzProtocolTypeDynamic) {
        if(instance->need_save_callback) {
            instance->need_save_callback(instance->need_save_context);
        }
    }
    subghz_txrx_idle(instance);
    subghz_txrx_speaker_off(instance);
}

FlipperFormat* subghz_txrx_get_fff_data(SubGhzTxRx* instance) {
    furi_assert(instance);
    return instance->fff_data;
}

SubGhzSetting* subghz_txrx_get_setting(SubGhzTxRx* instance) {
    furi_assert(instance);
    return instance->setting;
}

void subghz_txrx_stop(SubGhzTxRx* instance) {
    furi_assert(instance);

    switch(instance->txrx_state) {
    case SubGhzTxRxStateTx:
        subghz_txrx_tx_stop(instance);
        subghz_txrx_speaker_unmute(instance);
        break;
    case SubGhzTxRxStateRx:
        subghz_txrx_rx_end(instance);
        subghz_txrx_speaker_mute(instance);
        break;

    default:
        break;
    }
}

void subghz_txrx_hopper_update(SubGhzTxRx* instance, float stay_threshold) {
    furi_assert(instance);

    switch(instance->hopper_state) {
    case SubGhzHopperStateOFF:
    case SubGhzHopperStatePause:
        return;
    case SubGhzHopperStateRSSITimeOut:
        if(instance->hopper_timeout != 0) {
            instance->hopper_timeout--;
            return;
        }
        break;
    default:
        break;
    }
    //    Init value isn't using
    //    float rssi = -127.0f;
    if(instance->hopper_state != SubGhzHopperStateRSSITimeOut) {
        // See RSSI Calculation timings in CC1101 17.3 RSSI
        float rssi = subghz_devices_get_rssi(instance->radio_device);

        // Stay if RSSI is high enough
        if(rssi > stay_threshold) {
            instance->hopper_timeout = 10;
            instance->hopper_state = SubGhzHopperStateRSSITimeOut;
            return;
        }
    } else {
        instance->hopper_state = SubGhzHopperStateRunning;
    }
    // Select next frequency
    if(instance->hopper_idx_frequency <
       subghz_setting_get_hopper_frequency_count(instance->setting) - 1) {
        instance->hopper_idx_frequency++;
    } else {
        instance->hopper_idx_frequency = 0;
    }

    if(instance->txrx_state == SubGhzTxRxStateRx) {
        subghz_txrx_rx_end(instance);
    }
    if(instance->txrx_state == SubGhzTxRxStateIDLE) {
        subghz_receiver_reset(instance->receiver);
        instance->preset->frequency =
            subghz_setting_get_hopper_frequency(instance->setting, instance->hopper_idx_frequency);
        subghz_txrx_rx(instance, instance->preset->frequency);
    }
}

SubGhzHopperState subghz_txrx_hopper_get_state(SubGhzTxRx* instance) {
    furi_assert(instance);
    return instance->hopper_state;
}

void subghz_txrx_hopper_set_state(SubGhzTxRx* instance, SubGhzHopperState state) {
    furi_assert(instance);
    instance->hopper_state = state;
}

void subghz_txrx_hopper_unpause(SubGhzTxRx* instance) {
    furi_assert(instance);
    if(instance->hopper_state == SubGhzHopperStatePause) {
        instance->hopper_state = SubGhzHopperStateRunning;
    }
}

void subghz_txrx_hopper_pause(SubGhzTxRx* instance) {
    furi_assert(instance);
    if(instance->hopper_state == SubGhzHopperStateRunning) {
        instance->hopper_state = SubGhzHopperStatePause;
    }
}

void subghz_txrx_speaker_on(SubGhzTxRx* instance) {
    furi_assert(instance);
    if(instance->debug_pin_state) {
        subghz_devices_set_async_mirror_pin(instance->radio_device, &gpio_ibutton);
    }

    if(instance->speaker_state == SubGhzSpeakerStateEnable) {
        if(furi_hal_speaker_acquire(30)) {
            if(!instance->debug_pin_state) {
                subghz_devices_set_async_mirror_pin(instance->radio_device, &gpio_speaker);
            }
        } else {
            instance->speaker_state = SubGhzSpeakerStateDisable;
        }
    }
}

void subghz_txrx_speaker_off(SubGhzTxRx* instance) {
    furi_assert(instance);
    if(instance->debug_pin_state) {
        subghz_devices_set_async_mirror_pin(instance->radio_device, NULL);
    }
    if(instance->speaker_state != SubGhzSpeakerStateDisable) {
        if(furi_hal_speaker_is_mine()) {
            if(!instance->debug_pin_state) {
                subghz_devices_set_async_mirror_pin(instance->radio_device, NULL);
            }
            furi_hal_speaker_release();
            if(instance->speaker_state == SubGhzSpeakerStateShutdown)
                instance->speaker_state = SubGhzSpeakerStateDisable;
        }
    }
}

void subghz_txrx_speaker_mute(SubGhzTxRx* instance) {
    furi_assert(instance);
    if(instance->debug_pin_state) {
        subghz_devices_set_async_mirror_pin(instance->radio_device, NULL);
    }
    if(instance->speaker_state == SubGhzSpeakerStateEnable) {
        if(furi_hal_speaker_is_mine()) {
            if(!instance->debug_pin_state) {
                subghz_devices_set_async_mirror_pin(instance->radio_device, NULL);
            }
        }
    }
}

void subghz_txrx_speaker_unmute(SubGhzTxRx* instance) {
    furi_assert(instance);
    if(instance->debug_pin_state) {
        subghz_devices_set_async_mirror_pin(instance->radio_device, &gpio_ibutton);
    }
    if(instance->speaker_state == SubGhzSpeakerStateEnable) {
        if(furi_hal_speaker_is_mine()) {
            if(!instance->debug_pin_state) {
                subghz_devices_set_async_mirror_pin(instance->radio_device, &gpio_speaker);
            }
        }
    }
}

void subghz_txrx_speaker_set_state(SubGhzTxRx* instance, SubGhzSpeakerState state) {
    furi_assert(instance);
    instance->speaker_state = state;
}

SubGhzSpeakerState subghz_txrx_speaker_get_state(SubGhzTxRx* instance) {
    furi_assert(instance);
    return instance->speaker_state;
}

static void subghz_txrx_ensure_protocol(SubGhzTxRx* instance, const char* name) {
    if(subghz_txrx_plugins_can_change(instance) &&
       subghz_plugins_protocol_needs_load(instance->plugins, name)) {
        subghz_txrx_receiver_free_for_plugins(instance);
        subghz_plugins_ensure_protocol(instance->plugins, name);
        subghz_txrx_receiver_alloc_with_plugins(instance);
    }
}

static bool subghz_txrx_find_decoder(SubGhzTxRx* instance, const char* name) {
    if(!instance->receiver) {
        subghz_txrx_receiver_alloc_with_plugins(instance);
    }
    instance->decoder_result =
        subghz_receiver_search_decoder_base_by_name(instance->receiver, name);
    return instance->decoder_result != NULL;
}

bool subghz_txrx_load_decoder_by_name_protocol(SubGhzTxRx* instance, const char* name_protocol) {
    furi_assert(instance);
    furi_assert(name_protocol);
    // A saved file, a captured signal or Add Manually can need a protocol from a plugin that is
    // not loaded. The set of plugins can only change while the radio is idle.
    if(instance->txrx_state == SubGhzTxRxStateRx &&
       subghz_plugins_protocol_needs_load(instance->plugins, name_protocol)) {
        subghz_txrx_stop(instance);
        subghz_txrx_ensure_protocol(instance, name_protocol);
        subghz_txrx_rx_start(instance);
    } else {
        subghz_txrx_ensure_protocol(instance, name_protocol);
    }
    return subghz_txrx_find_decoder(instance, name_protocol);
}

SubGhzProtocolDecoderBase* subghz_txrx_get_decoder(SubGhzTxRx* instance) {
    furi_assert(instance);
    return instance->decoder_result;
}

bool subghz_txrx_protocol_is_serializable(SubGhzTxRx* instance) {
    furi_assert(instance);
    return (instance->decoder_result->protocol->flag & SubGhzProtocolFlag_Save) ==
           SubGhzProtocolFlag_Save;
}

bool subghz_txrx_protocol_is_transmittable(SubGhzTxRx* instance, bool check_type) {
    furi_assert(instance);
    const SubGhzProtocol* protocol = instance->decoder_result->protocol;
    if(check_type) {
        return ((protocol->flag & SubGhzProtocolFlag_Send) == SubGhzProtocolFlag_Send) &&
               protocol->encoder->deserialize && protocol->type == SubGhzProtocolTypeStatic;
    }
    return ((protocol->flag & SubGhzProtocolFlag_Send) == SubGhzProtocolFlag_Send) &&
           protocol->encoder->deserialize;
}

void subghz_txrx_receiver_set_filter(SubGhzTxRx* instance, SubGhzProtocolFlag filter) {
    furi_assert(instance);
    instance->receiver_filter = filter;
    instance->receiver_filter_set = true;
    if(instance->receiver) {
        subghz_receiver_set_filter(instance->receiver, filter);
    }
}

void subghz_txrx_receiver_set_ignore_filter(
    SubGhzTxRx* instance,
    SubGhzProtocolFilter ignore_filter) {
    furi_assert(instance);
    instance->receiver_ignore_filter = ignore_filter;
    instance->receiver_ignore_filter_set = true;
    if(instance->receiver) {
        subghz_receiver_set_ignore_filter(instance->receiver, ignore_filter);
    }
}

void subghz_txrx_set_rx_callback(
    SubGhzTxRx* instance,
    SubGhzReceiverCallback callback,
    void* context) {
    instance->rx_callback = callback;
    instance->rx_callback_context = context;
    if(instance->receiver) {
        subghz_receiver_set_rx_callback(instance->receiver, callback, context);
    }
}

void subghz_txrx_set_raw_file_encoder_worker_callback_end(
    SubGhzTxRx* instance,
    SubGhzProtocolEncoderRAWCallbackEnd callback,
    void* context) {
    subghz_protocol_raw_file_encoder_worker_set_callback_end(
        (SubGhzProtocolEncoderRAW*)subghz_transmitter_get_protocol_instance(instance->transmitter),
        callback,
        context);
}

bool subghz_txrx_radio_device_is_external_connected(SubGhzTxRx* instance, const char* name) {
    furi_assert(instance);

    bool is_connect = false;
    bool is_otg_enabled = furi_hal_power_is_otg_enabled();

    if(!is_otg_enabled) {
        subghz_txrx_radio_device_power_on(instance);
    }

    const SubGhzDevice* device = subghz_devices_get_by_name(name);
    if(device) {
        is_connect = subghz_devices_is_connect(device);
    }

    if(!is_otg_enabled) {
        subghz_txrx_radio_device_power_off(instance);
    }
    return is_connect;
}

SubGhzRadioDeviceType
    subghz_txrx_radio_device_set(SubGhzTxRx* instance, SubGhzRadioDeviceType radio_device_type) {
    furi_assert(instance);

    if(radio_device_type == SubGhzRadioDeviceTypeExternalCC1101 &&
       subghz_txrx_radio_device_is_external_connected(instance, SUBGHZ_DEVICE_CC1101_EXT_NAME)) {
        subghz_txrx_radio_device_power_on(instance);
        instance->radio_device = subghz_devices_get_by_name(SUBGHZ_DEVICE_CC1101_EXT_NAME);
        subghz_devices_begin(instance->radio_device);
        instance->radio_device_type = SubGhzRadioDeviceTypeExternalCC1101;
    } else {
        subghz_txrx_radio_device_power_off(instance);
        if(instance->radio_device_type != SubGhzRadioDeviceTypeInternal) {
            subghz_devices_end(instance->radio_device);
        }
        instance->radio_device = subghz_devices_get_by_name(SUBGHZ_DEVICE_CC1101_INT_NAME);
        instance->radio_device_type = SubGhzRadioDeviceTypeInternal;
    }

    return instance->radio_device_type;
}

SubGhzRadioDeviceType subghz_txrx_radio_device_get(SubGhzTxRx* instance) {
    furi_assert(instance);
    return instance->radio_device_type;
}

float subghz_txrx_radio_device_get_rssi(SubGhzTxRx* instance) {
    furi_assert(instance);
    return subghz_devices_get_rssi(instance->radio_device);
}

const char* subghz_txrx_radio_device_get_name(SubGhzTxRx* instance) {
    furi_assert(instance);
    return subghz_devices_get_name(instance->radio_device);
}

bool subghz_txrx_radio_device_is_frequency_valid(SubGhzTxRx* instance, uint32_t frequency) {
    furi_assert(instance);
    return subghz_devices_is_frequency_valid(instance->radio_device, frequency);
}

SubGhzTx subghz_txrx_radio_device_check_tx(SubGhzTxRx* instance, uint32_t frequency) {
    furi_assert(instance);
    return subghz_devices_check_tx(instance->radio_device, frequency);
}

void subghz_txrx_set_debug_pin_state(SubGhzTxRx* instance, bool state) {
    furi_assert(instance);
    instance->debug_pin_state = state;
}

bool subghz_txrx_get_debug_pin_state(SubGhzTxRx* instance) {
    furi_assert(instance);
    return instance->debug_pin_state;
}

void subghz_txrx_reset_dynamic_and_custom_btns(SubGhzTxRx* instance) {
    furi_assert(instance);
    subghz_environment_reset_keeloq(instance->environment);

    faac_slh_reset_prog_mode();

    subghz_custom_btns_reset();
}

SubGhzReceiver* subghz_txrx_get_receiver(SubGhzTxRx* instance) {
    furi_assert(instance);
    if(!instance->receiver) {
        subghz_txrx_receiver_alloc_with_plugins(instance);
    }
    return instance->receiver;
}

void subghz_txrx_set_default_preset(SubGhzTxRx* instance, uint32_t frequency) {
    furi_assert(instance);

    const char* default_modulation = "AM650";
    if(frequency == 0) {
        frequency = subghz_setting_get_default_frequency(subghz_txrx_get_setting(instance));
    }
    subghz_txrx_set_preset(instance, default_modulation, frequency, NAN, NAN, NULL, 0);
}

const char* subghz_txrx_set_preset_internal(
    SubGhzTxRx* instance,
    uint32_t frequency,
    uint8_t index,
    uint8_t tx_power) {
    furi_assert(instance);

    //Grab the prset name.
    SubGhzSetting* setting = subghz_txrx_get_setting(instance);
    const char* preset_name = subghz_setting_get_preset_name(setting, index);
    subghz_setting_set_default_frequency(setting, frequency);

    //Get the preset data now so we can set TX power.
    uint8_t* preset_data = subghz_setting_get_preset_data(setting, index);
    size_t preset_data_size = subghz_setting_get_preset_data_size(setting, index);

    //Edit TX power, if necessary.
    subghz_txrx_set_tx_power(preset_data, preset_data_size, tx_power);

    //Set the Updated Preset.
    subghz_txrx_set_preset(
        instance, preset_name, frequency, NAN, NAN, preset_data, preset_data_size);

    return preset_name;
}
