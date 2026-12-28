#include <furi.h>
#include <furi_hal.h>
#include "../test.h" // IWYU pragma: keep
#include <lib/subghz/receiver.h>
#include <lib/subghz/transmitter.h>
#include <lib/subghz/subghz_keystore.h>
#include <lib/subghz/subghz_file_encoder_worker.h>
#include <lib/subghz/protocols/protocol_items.h>
#include <lib/subghz/protocols/public_api.h>
#include <lib/subghz/protocols/keeloq_common.h>
#include <lib/subghz/blocks/generic.h>
#include <lib/subghz/blocks/custom_btn_i.h>
#include <flipper_format/flipper_format_i.h>
#include <lib/subghz/devices/devices.h>
#include <lib/subghz/devices/cc1101_configs.h>
#include <flipper_application/plugins/plugin_manager.h>
#include <loader/firmware_api/firmware_api.h>
#include <gui/gui.h>
#include <gui/canvas.h>
#include <gui/elements.h>
#include <applications/main/subghz/helpers/subghz_receiver_row.c>
#include <applications/main/subghz/subghz_history.c>
#undef TAG
#include <string.h>

#define TAG "SubGhzTest"

#define KEYSTORE_DIR_NAME       EXT_PATH("subghz/assets/keeloq_mfcodes")
#define CAME_ATOMO_DIR_NAME     EXT_PATH("subghz/assets/came_atomo")
#define NICE_FLOR_S_DIR_NAME    EXT_PATH("subghz/assets/nice_flor_s")
#define ALUTECH_AT_4N_DIR_NAME  EXT_PATH("subghz/assets/alutech_at_4n")
#define TEST_RANDOM_DIR_NAME    EXT_PATH("unit_tests/subghz/test_random_raw.sub")
#define TEST_RANDOM_COUNT_PARSE 326
#define TEST_TIMEOUT            10000

static SubGhzEnvironment* environment_handler;
static SubGhzReceiver* receiver_handler;
//static SubGhzTransmitter* transmitter_handler;
static SubGhzFileEncoderWorker* file_worker_encoder_handler;
static uint16_t subghz_test_decoder_count = 0;

/* Most decoders live in SD card bundles (applications/main/subghz/plugins), and they don't all fit
 * in RAM next to the unit tests. So the tests have the firmware's protocols and one bundle at a
 * time: the last one that a test asked for with subghz_test_use_protocol(). */
#define SUBGHZ_TEST_BUNDLE(id) EXT_PATH("apps_assets/subghz/plugins/subghz_plugin_" id ".fal")
static const char* const subghz_test_bundles[] = {
    SUBGHZ_TEST_BUNDLE("remotes1"),
    SUBGHZ_TEST_BUNDLE("remotes2"),
    SUBGHZ_TEST_BUNDLE("remotes3"),
    SUBGHZ_TEST_BUNDLE("remotes4"),
    SUBGHZ_TEST_BUNDLE("remotes5"),
    SUBGHZ_TEST_BUNDLE("ht12x"),
    SUBGHZ_TEST_BUNDLE("ansonic"),
};
static PluginManager* subghz_test_bundle_manager = NULL;
static const SubGhzProtocol** subghz_test_items = NULL;
static SubGhzProtocolRegistry subghz_test_registry;

static void subghz_test_rx_callback(
    SubGhzReceiver* receiver,
    SubGhzProtocolDecoderBase* decoder_base,
    void* context) {
    UNUSED(receiver);
    UNUSED(context);
    FuriString* text;
    text = furi_string_alloc();
    subghz_protocol_decoder_base_get_string(decoder_base, text);
    subghz_receiver_reset(receiver_handler);
    FURI_LOG_T(TAG, "\r\n%s", furi_string_get_cstr(text));
    furi_string_free(text);
    subghz_test_decoder_count++;
}

static void subghz_test_receiver_alloc(void) {
    receiver_handler = subghz_receiver_alloc_init(environment_handler);
    subghz_receiver_set_filter(receiver_handler, SubGhzProtocolFlag_Decodable);
    subghz_receiver_set_rx_callback(receiver_handler, subghz_test_rx_callback, NULL);
}

static void subghz_test_receiver_and_bundle_free(void) {
    // The receiver first: its decoders run code from the bundle
    if(receiver_handler) subghz_receiver_free(receiver_handler);
    receiver_handler = NULL;
    subghz_environment_set_protocol_registry(environment_handler, &subghz_protocol_registry);
    if(subghz_test_bundle_manager) plugin_manager_free(subghz_test_bundle_manager);
    subghz_test_bundle_manager = NULL;
    free(subghz_test_items);
    subghz_test_items = NULL;
}

static const SubGhzProtocolPlugin*
    subghz_test_bundle_load(PluginManager** manager, const char* path) {
    *manager = plugin_manager_alloc(
        SUBGHZ_PROTOCOL_PLUGIN_APP_ID, SUBGHZ_PROTOCOL_PLUGIN_API_VERSION, firmware_api_interface);
    if(plugin_manager_load_single(*manager, path) != PluginManagerErrorNone) {
        FURI_LOG_E(TAG, "Cannot load %s", path);
        return NULL;
    }
    return plugin_manager_get_ep(*manager, 0);
}

static bool subghz_test_use_protocol(const char* name) {
    if(subghz_protocol_registry_get_by_name(
           subghz_environment_get_protocol_registry(environment_handler), name)) {
        return true;
    }
    subghz_test_receiver_and_bundle_free();

    bool found = false;
    for(size_t i = 0; i < COUNT_OF(subghz_test_bundles) && !found; i++) {
        const SubGhzProtocolPlugin* bundle =
            subghz_test_bundle_load(&subghz_test_bundle_manager, subghz_test_bundles[i]);
        for(size_t j = 0; bundle && j < bundle->count; j++) {
            if(strcmp(bundle->items[j]->name, name) == 0) found = true;
        }
        if(found) {
            const size_t firmware = subghz_protocol_registry_count(&subghz_protocol_registry);
            const size_t count = firmware + bundle->count;
            subghz_test_items = malloc(count * sizeof(SubGhzProtocol*));
            for(size_t j = 0; j < count; j++) {
                subghz_test_items[j] =
                    j < firmware ?
                        subghz_protocol_registry_get_by_index(&subghz_protocol_registry, j) :
                        bundle->items[j - firmware];
            }
            const SubGhzProtocolRegistry registry = {.items = subghz_test_items, .size = count};
            memcpy(&subghz_test_registry, &registry, sizeof(registry));
            subghz_environment_set_protocol_registry(environment_handler, &subghz_test_registry);
        } else {
            plugin_manager_free(subghz_test_bundle_manager);
            subghz_test_bundle_manager = NULL;
        }
    }
    if(!found) FURI_LOG_E(TAG, "No bundle has %s", name);
    subghz_test_receiver_alloc();
    return found;
}

static void subghz_test_init(void) {
    environment_handler = subghz_environment_alloc();
    subghz_environment_set_nice_flor_s_rainbow_table_file_name(
        environment_handler, NICE_FLOR_S_DIR_NAME);
    subghz_environment_set_alutech_at_4n_rainbow_table_file_name(
        environment_handler, ALUTECH_AT_4N_DIR_NAME);
    // This also unpacks the bundles from subghz.fap when the app has not been opened yet
    subghz_environment_load_plugins(environment_handler);
    subghz_environment_unload_plugins(environment_handler);
    subghz_environment_set_protocol_registry(environment_handler, &subghz_protocol_registry);

    subghz_devices_init();

    subghz_test_receiver_alloc();
}

static void subghz_test_deinit(void) {
    subghz_devices_deinit();
    subghz_test_receiver_and_bundle_free();
    subghz_environment_free(environment_handler);
}

static bool subghz_decoder_test(const char* path, const char* name_decoder) {
    subghz_test_decoder_count = 0;
    if(!subghz_test_use_protocol(name_decoder)) return false;
    uint32_t test_start = furi_get_tick();

    SubGhzProtocolDecoderBase* decoder =
        subghz_receiver_search_decoder_base_by_name(receiver_handler, name_decoder);

    if(decoder) {
        file_worker_encoder_handler = subghz_file_encoder_worker_alloc();
        if(subghz_file_encoder_worker_start(file_worker_encoder_handler, path, NULL)) {
            // the worker needs a file in order to open and read part of the file
            furi_delay_ms(100);

            LevelDuration level_duration;
            while(furi_get_tick() - test_start < TEST_TIMEOUT) {
                level_duration =
                    subghz_file_encoder_worker_get_level_duration(file_worker_encoder_handler);
                if(!level_duration_is_reset(level_duration)) {
                    bool level = level_duration_get_level(level_duration);
                    uint32_t duration = level_duration_get_duration(level_duration);
                    // Yield, to load data inside the worker
                    furi_thread_yield();
                    decoder->protocol->decoder->feed(decoder, level, duration);
                } else {
                    break;
                }
            }
            furi_delay_ms(10);
        }
        if(subghz_file_encoder_worker_is_running(file_worker_encoder_handler)) {
            subghz_file_encoder_worker_stop(file_worker_encoder_handler);
        }
        subghz_file_encoder_worker_free(file_worker_encoder_handler);
    }
    FURI_LOG_T(TAG, "Decoder count parse %d", subghz_test_decoder_count);
    if(furi_get_tick() - test_start > TEST_TIMEOUT) {
        printf("Test decoder %s ERROR TimeOut\r\n", name_decoder);
        return false;
    } else {
        return subghz_test_decoder_count ? true : false;
    }
}

// Noise, with every protocol of the library in its slot: TEST_RANDOM_COUNT_PARSE is what they
// make of it
static bool subghz_decode_random_test(const char* path) {
    subghz_test_decoder_count = 0;
    subghz_test_receiver_and_bundle_free();
    subghz_test_receiver_alloc();
    uint32_t test_start = furi_get_tick();

    file_worker_encoder_handler = subghz_file_encoder_worker_alloc();
    if(subghz_file_encoder_worker_start(file_worker_encoder_handler, path, NULL)) {
        // the worker needs a file in order to open and read part of the file
        furi_delay_ms(100);

        LevelDuration level_duration;
        while(furi_get_tick() - test_start < TEST_TIMEOUT * 10) {
            level_duration =
                subghz_file_encoder_worker_get_level_duration(file_worker_encoder_handler);
            if(!level_duration_is_reset(level_duration)) {
                bool level = level_duration_get_level(level_duration);
                uint32_t duration = level_duration_get_duration(level_duration);
                // Yield, to load data inside the worker
                furi_thread_yield();
                subghz_receiver_decode(receiver_handler, level, duration);
            } else {
                break;
            }
        }
        furi_delay_ms(10);
        if(subghz_file_encoder_worker_is_running(file_worker_encoder_handler)) {
            subghz_file_encoder_worker_stop(file_worker_encoder_handler);
        }
        subghz_file_encoder_worker_free(file_worker_encoder_handler);
    }
    FURI_LOG_I(TAG, "Random test: %d signals", subghz_test_decoder_count);
    if(furi_get_tick() - test_start > TEST_TIMEOUT * 10) {
        printf("Random test ERROR TimeOut\r\n");
        return false;
    } else if(subghz_test_decoder_count == TEST_RANDOM_COUNT_PARSE) {
        return true;
    } else {
        return false;
    }
}

static bool subghz_encoder_test(const char* path) {
    subghz_test_decoder_count = 0;
    uint32_t test_start = furi_get_tick();
    FuriString* temp_str;
    temp_str = furi_string_alloc();
    bool file_load = false;

    Storage* storage = furi_record_open(RECORD_STORAGE);
    FlipperFormat* fff_data_file = flipper_format_file_alloc(storage);

    do {
        if(!flipper_format_file_open_existing(fff_data_file, path)) {
            FURI_LOG_E(TAG, "Error open file %s", path);
            break;
        }

        if(!flipper_format_read_string(fff_data_file, "Preset", temp_str)) {
            FURI_LOG_E(TAG, "Missing Preset");
            break;
        }

        if(!flipper_format_read_string(fff_data_file, "Protocol", temp_str)) {
            FURI_LOG_E(TAG, "Missing Protocol");
            break;
        }
        file_load = true;
    } while(false);
    if(file_load && subghz_test_use_protocol(furi_string_get_cstr(temp_str))) {
        SubGhzTransmitter* transmitter =
            subghz_transmitter_alloc_init(environment_handler, furi_string_get_cstr(temp_str));
        subghz_transmitter_deserialize(transmitter, fff_data_file);

        SubGhzProtocolDecoderBase* decoder = subghz_receiver_search_decoder_base_by_name(
            receiver_handler, furi_string_get_cstr(temp_str));

        if(decoder) {
            // On the air two durations of the same level in a row are one long one
            bool level = false;
            uint32_t duration = 0;
            while(furi_get_tick() - test_start < TEST_TIMEOUT) {
                LevelDuration level_duration = subghz_transmitter_yield(transmitter);
                const bool end = level_duration_is_reset(level_duration);
                if(duration && (end || level_duration_get_level(level_duration) != level)) {
                    decoder->protocol->decoder->feed(decoder, level, duration);
                    duration = 0;
                }
                if(end) break;
                level = level_duration_get_level(level_duration);
                duration += level_duration_get_duration(level_duration);
            }
            furi_delay_ms(10);
        }
        subghz_transmitter_free(transmitter);
    }
    flipper_format_free(fff_data_file);
    FURI_LOG_T(TAG, "Decoder count parse %d", subghz_test_decoder_count);
    if(furi_get_tick() - test_start > TEST_TIMEOUT) {
        printf("Test encoder %s ERROR TimeOut\r\n", furi_string_get_cstr(temp_str));
        subghz_test_decoder_count = 0;
    }
    furi_string_free(temp_str);

    return subghz_test_decoder_count ? true : false;
}

MU_TEST(subghz_keystore_test) {
    mu_assert(
        subghz_environment_load_keystore(environment_handler, KEYSTORE_DIR_NAME),
        "Test keystore error");
}

typedef enum {
    SubGhzHalAsyncTxTestTypeNormal,
    SubGhzHalAsyncTxTestTypeInvalidStart,
    SubGhzHalAsyncTxTestTypeInvalidMid,
    SubGhzHalAsyncTxTestTypeInvalidEnd,
    SubGhzHalAsyncTxTestTypeResetStart,
    SubGhzHalAsyncTxTestTypeResetMid,
    SubGhzHalAsyncTxTestTypeResetEnd,
} SubGhzHalAsyncTxTestType;

typedef struct {
    SubGhzHalAsyncTxTestType type;
    size_t pos;
} SubGhzHalAsyncTxTest;

#define SUBGHZ_HAL_TEST_DURATION 3

static LevelDuration subghz_hal_async_tx_test_yield(void* context) {
    SubGhzHalAsyncTxTest* test = context;
    bool is_odd = test->pos % 2;

    if(test->type == SubGhzHalAsyncTxTestTypeNormal) {
        if(test->pos < FURI_HAL_SUBGHZ_ASYNC_TX_BUFFER_FULL * 8) {
            test->pos++;
            return level_duration_make(is_odd, SUBGHZ_HAL_TEST_DURATION);
        } else if(test->pos == FURI_HAL_SUBGHZ_ASYNC_TX_BUFFER_FULL * 8) {
            test->pos++;
            return level_duration_reset();
        } else {
            furi_crash("Yield after reset");
        }
    } else if(test->type == SubGhzHalAsyncTxTestTypeInvalidStart) {
        if(test->pos == 0) {
            test->pos++;
            return level_duration_make(!is_odd, SUBGHZ_HAL_TEST_DURATION);
        } else if(test->pos < FURI_HAL_SUBGHZ_ASYNC_TX_BUFFER_FULL * 8) {
            test->pos++;
            return level_duration_make(is_odd, SUBGHZ_HAL_TEST_DURATION);
        } else if(test->pos == FURI_HAL_SUBGHZ_ASYNC_TX_BUFFER_FULL * 8) {
            test->pos++;
            return level_duration_reset();
        } else {
            furi_crash("Yield after reset");
        }
    } else if(test->type == SubGhzHalAsyncTxTestTypeInvalidMid) {
        if(test->pos == FURI_HAL_SUBGHZ_ASYNC_TX_BUFFER_HALF / 2) {
            test->pos++;
            return level_duration_make(!is_odd, SUBGHZ_HAL_TEST_DURATION);
        } else if(test->pos < FURI_HAL_SUBGHZ_ASYNC_TX_BUFFER_FULL * 8) {
            test->pos++;
            return level_duration_make(is_odd, SUBGHZ_HAL_TEST_DURATION);
        } else if(test->pos == FURI_HAL_SUBGHZ_ASYNC_TX_BUFFER_FULL * 8) {
            test->pos++;
            return level_duration_reset();
        } else {
            furi_crash("Yield after reset");
        }
    } else if(test->type == SubGhzHalAsyncTxTestTypeInvalidEnd) {
        if(test->pos == FURI_HAL_SUBGHZ_ASYNC_TX_BUFFER_FULL - 1) {
            test->pos++;
            return level_duration_make(!is_odd, SUBGHZ_HAL_TEST_DURATION);
        } else if(test->pos < FURI_HAL_SUBGHZ_ASYNC_TX_BUFFER_FULL * 8) {
            test->pos++;
            return level_duration_make(is_odd, SUBGHZ_HAL_TEST_DURATION);
        } else if(test->pos == FURI_HAL_SUBGHZ_ASYNC_TX_BUFFER_FULL * 8) {
            test->pos++;
            return level_duration_reset();
        } else {
            furi_crash("Yield after reset");
        }
    } else if(test->type == SubGhzHalAsyncTxTestTypeResetStart) {
        if(test->pos == 0) {
            test->pos++;
            return level_duration_reset();
        } else {
            furi_crash("Yield after reset");
        }
    } else if(test->type == SubGhzHalAsyncTxTestTypeResetMid) {
        if(test->pos < FURI_HAL_SUBGHZ_ASYNC_TX_BUFFER_HALF / 2) {
            test->pos++;
            return level_duration_make(is_odd, SUBGHZ_HAL_TEST_DURATION);
        } else if(test->pos == FURI_HAL_SUBGHZ_ASYNC_TX_BUFFER_HALF / 2) {
            test->pos++;
            return level_duration_reset();
        } else {
            furi_crash("Yield after reset");
        }
    } else if(test->type == SubGhzHalAsyncTxTestTypeResetEnd) {
        if(test->pos < FURI_HAL_SUBGHZ_ASYNC_TX_BUFFER_FULL) {
            test->pos++;
            return level_duration_make(is_odd, SUBGHZ_HAL_TEST_DURATION);
        } else if(test->pos == FURI_HAL_SUBGHZ_ASYNC_TX_BUFFER_FULL) {
            test->pos++;
            return level_duration_reset();
        } else {
            furi_crash("Yield after reset");
        }
    } else {
        furi_crash();
    }
}

bool subghz_hal_async_tx_test_run(SubGhzHalAsyncTxTestType type) {
    SubGhzHalAsyncTxTest test = {0};
    test.type = type;
    furi_hal_subghz_reset();
    furi_hal_subghz_load_custom_preset(subghz_device_cc1101_preset_ook_650khz_async_regs);
    furi_hal_subghz_set_frequency_and_path(433920000);

    if(!furi_hal_subghz_start_async_tx(subghz_hal_async_tx_test_yield, &test)) {
        mu_warn("SubGHZ transmission is prohibited");
        return false;
    }

    FuriHalCortexTimer timer = furi_hal_cortex_timer_get(30000000);

    while(!furi_hal_subghz_is_async_tx_complete()) {
        if(furi_hal_cortex_timer_is_expired(timer)) {
            furi_hal_subghz_stop_async_tx();
            furi_hal_subghz_sleep();
            return false;
        }
        furi_delay_ms(10);
    }
    furi_hal_subghz_stop_async_tx();
    furi_hal_subghz_sleep();

    return true;
}

MU_TEST(subghz_hal_async_tx_test) {
    mu_assert(
        subghz_hal_async_tx_test_run(SubGhzHalAsyncTxTestTypeNormal),
        "Test furi_hal_async_tx normal");
    mu_assert(
        subghz_hal_async_tx_test_run(SubGhzHalAsyncTxTestTypeInvalidStart),
        "Test furi_hal_async_tx invalid start");
    mu_assert(
        subghz_hal_async_tx_test_run(SubGhzHalAsyncTxTestTypeInvalidMid),
        "Test furi_hal_async_tx invalid mid");
    mu_assert(
        subghz_hal_async_tx_test_run(SubGhzHalAsyncTxTestTypeInvalidEnd),
        "Test furi_hal_async_tx invalid end");
    mu_assert(
        subghz_hal_async_tx_test_run(SubGhzHalAsyncTxTestTypeResetStart),
        "Test furi_hal_async_tx reset start");
    mu_assert(
        subghz_hal_async_tx_test_run(SubGhzHalAsyncTxTestTypeResetMid),
        "Test furi_hal_async_tx reset mid");
    mu_assert(
        subghz_hal_async_tx_test_run(SubGhzHalAsyncTxTestTypeResetEnd),
        "Test furi_hal_async_tx reset end");
}

//test decoders
MU_TEST(subghz_decoder_came_atomo_test) {
    mu_assert(
        subghz_decoder_test(
            EXT_PATH("unit_tests/subghz/came_atomo_raw.sub"), SUBGHZ_PROTOCOL_CAME_ATOMO_NAME),
        "Test decoder " SUBGHZ_PROTOCOL_CAME_ATOMO_NAME " error\r\n");
}

MU_TEST(subghz_decoder_came_test) {
    mu_assert(
        subghz_decoder_test(EXT_PATH("unit_tests/subghz/came_raw.sub"), SUBGHZ_PROTOCOL_CAME_NAME),
        "Test decoder " SUBGHZ_PROTOCOL_CAME_NAME " error\r\n");
}

MU_TEST(subghz_decoder_came_twee_test) {
    mu_assert(
        subghz_decoder_test(
            EXT_PATH("unit_tests/subghz/came_twee_raw.sub"), SUBGHZ_PROTOCOL_CAME_TWEE_NAME),
        "Test decoder " SUBGHZ_PROTOCOL_CAME_TWEE_NAME " error\r\n");
}

MU_TEST(subghz_decoder_faac_slh_test) {
    mu_assert(
        subghz_decoder_test(
            EXT_PATH("unit_tests/subghz/faac_slh_raw.sub"), SUBGHZ_PROTOCOL_FAAC_SLH_NAME),
        "Test decoder " SUBGHZ_PROTOCOL_FAAC_SLH_NAME " error\r\n");
}

MU_TEST(subghz_decoder_gate_tx_test) {
    mu_assert(
        subghz_decoder_test(
            EXT_PATH("unit_tests/subghz/gate_tx_raw.sub"), SUBGHZ_PROTOCOL_GATE_TX_NAME),
        "Test decoder " SUBGHZ_PROTOCOL_GATE_TX_NAME " error\r\n");
}

MU_TEST(subghz_decoder_hormann_hsm_test) {
    mu_assert(
        subghz_decoder_test(
            EXT_PATH("unit_tests/subghz/hormann_hsm_raw.sub"), SUBGHZ_PROTOCOL_HORMANN_HSM_NAME),
        "Test decoder " SUBGHZ_PROTOCOL_HORMANN_HSM_NAME " error\r\n");
}

MU_TEST(subghz_decoder_ido_test) {
    mu_assert(
        subghz_decoder_test(
            EXT_PATH("unit_tests/subghz/ido_117_111_raw.sub"), SUBGHZ_PROTOCOL_IDO_NAME),
        "Test decoder " SUBGHZ_PROTOCOL_IDO_NAME " error\r\n");
}

MU_TEST(subghz_decoder_keeloq_test) {
    mu_assert(
        subghz_decoder_test(
            EXT_PATH("unit_tests/subghz/doorhan_raw.sub"), SUBGHZ_PROTOCOL_KEELOQ_NAME),
        "Test decoder " SUBGHZ_PROTOCOL_KEELOQ_NAME " error\r\n");
}

MU_TEST(subghz_decoder_nero_radio_test) {
    mu_assert(
        subghz_decoder_test(
            EXT_PATH("unit_tests/subghz/nero_radio_raw.sub"), SUBGHZ_PROTOCOL_NERO_RADIO_NAME),
        "Test decoder " SUBGHZ_PROTOCOL_NERO_RADIO_NAME " error\r\n");
}

MU_TEST(subghz_decoder_nero_sketch_test) {
    mu_assert(
        subghz_decoder_test(
            EXT_PATH("unit_tests/subghz/nero_sketch_raw.sub"), SUBGHZ_PROTOCOL_NERO_SKETCH_NAME),
        "Test decoder " SUBGHZ_PROTOCOL_NERO_SKETCH_NAME " error\r\n");
}

MU_TEST(subghz_decoder_nice_flo_test) {
    mu_assert(
        subghz_decoder_test(
            EXT_PATH("unit_tests/subghz/nice_flo_raw.sub"), SUBGHZ_PROTOCOL_NICE_FLO_NAME),
        "Test decoder " SUBGHZ_PROTOCOL_NICE_FLO_NAME " error\r\n");
}

MU_TEST(subghz_decoder_nice_flor_s_test) {
    mu_assert(
        subghz_decoder_test(
            EXT_PATH("unit_tests/subghz/nice_flor_s_raw.sub"), SUBGHZ_PROTOCOL_NICE_FLOR_S_NAME),
        "Test decoder " SUBGHZ_PROTOCOL_NICE_FLOR_S_NAME " error\r\n");
}

MU_TEST(subghz_decoder_princeton_test) {
    mu_assert(
        subghz_decoder_test(
            EXT_PATH("unit_tests/subghz/Princeton_raw.sub"), SUBGHZ_PROTOCOL_PRINCETON_NAME),
        "Test decoder " SUBGHZ_PROTOCOL_PRINCETON_NAME " error\r\n");
}

MU_TEST(subghz_decoder_somfy_keytis_test) {
    mu_assert(
        subghz_decoder_test(
            EXT_PATH("unit_tests/subghz/Somfy_keytis_raw.sub"), SUBGHZ_PROTOCOL_SOMFY_KEYTIS_NAME),
        "Test decoder " SUBGHZ_PROTOCOL_SOMFY_KEYTIS_NAME " error\r\n");
}

MU_TEST(subghz_decoder_somfy_telis_test) {
    mu_assert(
        subghz_decoder_test(
            EXT_PATH("unit_tests/subghz/somfy_telis_raw.sub"), SUBGHZ_PROTOCOL_SOMFY_TELIS_NAME),
        "Test decoder " SUBGHZ_PROTOCOL_SOMFY_TELIS_NAME " error\r\n");
}

MU_TEST(subghz_decoder_linear_test) {
    mu_assert(
        subghz_decoder_test(
            EXT_PATH("unit_tests/subghz/linear_raw.sub"), SUBGHZ_PROTOCOL_LINEAR_NAME),
        "Test decoder " SUBGHZ_PROTOCOL_LINEAR_NAME " error\r\n");
}

MU_TEST(subghz_decoder_linear_delta3_test) {
    mu_assert(
        subghz_decoder_test(
            EXT_PATH("unit_tests/subghz/linear_delta3_raw.sub"),
            SUBGHZ_PROTOCOL_LINEAR_DELTA3_NAME),
        "Test decoder " SUBGHZ_PROTOCOL_LINEAR_DELTA3_NAME " error\r\n");
}

MU_TEST(subghz_decoder_megacode_test) {
    mu_assert(
        subghz_decoder_test(
            EXT_PATH("unit_tests/subghz/megacode_raw.sub"), SUBGHZ_PROTOCOL_MEGACODE_NAME),
        "Test decoder " SUBGHZ_PROTOCOL_MEGACODE_NAME " error\r\n");
}

MU_TEST(subghz_decoder_secplus_v1_test) {
    mu_assert(
        subghz_decoder_test(
            EXT_PATH("unit_tests/subghz/security_pls_1_0_raw.sub"),
            SUBGHZ_PROTOCOL_SECPLUS_V1_NAME),
        "Test decoder " SUBGHZ_PROTOCOL_SECPLUS_V1_NAME " error\r\n");
}

MU_TEST(subghz_decoder_secplus_v2_test) {
    mu_assert(
        subghz_decoder_test(
            EXT_PATH("unit_tests/subghz/security_pls_2_0_raw.sub"),
            SUBGHZ_PROTOCOL_SECPLUS_V2_NAME),
        "Test decoder " SUBGHZ_PROTOCOL_SECPLUS_V2_NAME " error\r\n");
}

MU_TEST(subghz_decoder_holtek_test) {
    mu_assert(
        subghz_decoder_test(
            EXT_PATH("unit_tests/subghz/holtek_raw.sub"), SUBGHZ_PROTOCOL_HOLTEK_NAME),
        "Test decoder " SUBGHZ_PROTOCOL_HOLTEK_NAME " error\r\n");
}

MU_TEST(subghz_decoder_power_smart_test) {
    mu_assert(
        subghz_decoder_test(
            EXT_PATH("unit_tests/subghz/power_smart_raw.sub"), SUBGHZ_PROTOCOL_POWER_SMART_NAME),
        "Test decoder " SUBGHZ_PROTOCOL_POWER_SMART_NAME " error\r\n");
}

MU_TEST(subghz_decoder_marantec_test) {
    mu_assert(
        subghz_decoder_test(
            EXT_PATH("unit_tests/subghz/marantec_raw.sub"), SUBGHZ_PROTOCOL_MARANTEC_NAME),
        "Test decoder " SUBGHZ_PROTOCOL_MARANTEC_NAME " error\r\n");
}

MU_TEST(subghz_decoder_bett_test) {
    mu_assert(
        subghz_decoder_test(EXT_PATH("unit_tests/subghz/bett_raw.sub"), SUBGHZ_PROTOCOL_BETT_NAME),
        "Test decoder " SUBGHZ_PROTOCOL_BETT_NAME " error\r\n");
}

MU_TEST(subghz_decoder_doitrand_test) {
    mu_assert(
        subghz_decoder_test(
            EXT_PATH("unit_tests/subghz/doitrand_raw.sub"), SUBGHZ_PROTOCOL_DOITRAND_NAME),
        "Test decoder " SUBGHZ_PROTOCOL_DOITRAND_NAME " error\r\n");
}

MU_TEST(subghz_decoder_phoenix_v2_test) {
    mu_assert(
        subghz_decoder_test(
            EXT_PATH("unit_tests/subghz/phoenix_v2_raw.sub"), SUBGHZ_PROTOCOL_PHOENIX_V2_NAME),
        "Test decoder " SUBGHZ_PROTOCOL_PHOENIX_V2_NAME " error\r\n");
}

MU_TEST(subghz_decoder_honeywell_wdb_test) {
    mu_assert(
        subghz_decoder_test(
            EXT_PATH("unit_tests/subghz/honeywell_wdb_raw.sub"),
            SUBGHZ_PROTOCOL_HONEYWELL_WDB_NAME),
        "Test decoder " SUBGHZ_PROTOCOL_HONEYWELL_WDB_NAME " error\r\n");
}

MU_TEST(subghz_decoder_magellan_test) {
    mu_assert(
        subghz_decoder_test(
            EXT_PATH("unit_tests/subghz/magellan_raw.sub"), SUBGHZ_PROTOCOL_MAGELLAN_NAME),
        "Test decoder " SUBGHZ_PROTOCOL_MAGELLAN_NAME " error\r\n");
}

MU_TEST(subghz_decoder_intertechno_v3_test) {
    mu_assert(
        subghz_decoder_test(
            EXT_PATH("unit_tests/subghz/intertechno_v3_raw.sub"),
            SUBGHZ_PROTOCOL_INTERTECHNO_V3_NAME),
        "Test decoder " SUBGHZ_PROTOCOL_INTERTECHNO_V3_NAME " error\r\n");
}

MU_TEST(subghz_decoder_clemsa_test) {
    mu_assert(
        subghz_decoder_test(
            EXT_PATH("unit_tests/subghz/clemsa_raw.sub"), SUBGHZ_PROTOCOL_CLEMSA_NAME),
        "Test decoder " SUBGHZ_PROTOCOL_CLEMSA_NAME " error\r\n");
}

MU_TEST(subghz_decoder_ansonic_test) {
    mu_assert(
        subghz_decoder_test(
            EXT_PATH("unit_tests/subghz/ansonic_raw.sub"), SUBGHZ_PROTOCOL_ANSONIC_NAME),
        "Test decoder " SUBGHZ_PROTOCOL_ANSONIC_NAME " error\r\n");
}

MU_TEST(subghz_decoder_smc5326_test) {
    mu_assert(
        subghz_decoder_test(
            EXT_PATH("unit_tests/subghz/smc5326_raw.sub"), SUBGHZ_PROTOCOL_SMC5326_NAME),
        "Test decoder " SUBGHZ_PROTOCOL_SMC5326_NAME " error\r\n");
}

MU_TEST(subghz_decoder_holtek_ht12x_test) {
    mu_assert(
        subghz_decoder_test(
            EXT_PATH("unit_tests/subghz/holtek_ht12x_raw.sub"), SUBGHZ_PROTOCOL_HOLTEK_HT12X_NAME),
        "Test decoder " SUBGHZ_PROTOCOL_HOLTEK_HT12X_NAME " error\r\n");
}

MU_TEST(subghz_decoder_dooya_test) {
    mu_assert(
        subghz_decoder_test(
            EXT_PATH("unit_tests/subghz/dooya_raw.sub"), SUBGHZ_PROTOCOL_DOOYA_NAME),
        "Test decoder " SUBGHZ_PROTOCOL_DOOYA_NAME " error\r\n");
}

MU_TEST(subghz_decoder_alutech_at_4n_test) {
    mu_assert(
        subghz_decoder_test(
            EXT_PATH("unit_tests/subghz/alutech_at_4n_raw.sub"),
            SUBGHZ_PROTOCOL_ALUTECH_AT_4N_NAME),
        "Test decoder " SUBGHZ_PROTOCOL_ALUTECH_AT_4N_NAME " error\r\n");
}

MU_TEST(subghz_decoder_nice_one_test) {
    mu_assert(
        subghz_decoder_test(
            EXT_PATH("unit_tests/subghz/nice_one_raw.sub"), SUBGHZ_PROTOCOL_NICE_FLOR_S_NAME),
        "Test decoder " SUBGHZ_PROTOCOL_NICE_FLOR_S_NAME " error\r\n");
}

MU_TEST(subghz_decoder_kinggates_stylo4k_test) {
    mu_assert(
        subghz_decoder_test(
            EXT_PATH("unit_tests/subghz/kinggates_stylo4k_raw.sub"),
            SUBGHZ_PROTOCOL_KINGGATES_STYLO_4K_NAME),
        "Test decoder " SUBGHZ_PROTOCOL_KINGGATES_STYLO_4K_NAME " error\r\n");
}

MU_TEST(subghz_decoder_mastercode_test) {
    mu_assert(
        subghz_decoder_test(
            EXT_PATH("unit_tests/subghz/mastercode_raw.sub"), SUBGHZ_PROTOCOL_MASTERCODE_NAME),
        "Test decoder " SUBGHZ_PROTOCOL_MASTERCODE_NAME " error\r\n");
}

MU_TEST(subghz_decoder_dickert_test) {
    mu_assert(
        subghz_decoder_test(
            EXT_PATH("unit_tests/subghz/dickert_raw.sub"), SUBGHZ_PROTOCOL_DICKERT_MAHS_NAME),
        "Test decoder " SUBGHZ_PROTOCOL_DICKERT_MAHS_NAME " error\r\n");
}

MU_TEST(subghz_decoder_legrand_test) {
    mu_assert(
        subghz_decoder_test(
            EXT_PATH("unit_tests/subghz/legrand_raw.sub"), SUBGHZ_PROTOCOL_LEGRAND_NAME),
        "Test decoder " SUBGHZ_PROTOCOL_LEGRAND_NAME " error\r\n");
}

MU_TEST(subghz_decoder_marantec24_test) {
    mu_assert(
        subghz_decoder_test(
            EXT_PATH("unit_tests/subghz/marantec24_raw.sub"), SUBGHZ_PROTOCOL_MARANTEC24_NAME),
        "Test decoder " SUBGHZ_PROTOCOL_MARANTEC24_NAME " error\r\n");
}

MU_TEST(subghz_decoder_roger_test) {
    mu_assert(
        subghz_decoder_test(
            EXT_PATH("unit_tests/subghz/roger_raw.sub"), SUBGHZ_PROTOCOL_ROGER_NAME),
        "Test decoder " SUBGHZ_PROTOCOL_ROGER_NAME " error\r\n");
}

MU_TEST(subghz_decoder_feron_test) {
    mu_assert(
        subghz_decoder_test(
            EXT_PATH("unit_tests/subghz/feron_raw.sub"), SUBGHZ_PROTOCOL_FERON_NAME),
        "Test decoder " SUBGHZ_PROTOCOL_FERON_NAME " error\r\n");
}

MU_TEST(subghz_decoder_gangqi_test) {
    mu_assert(
        subghz_decoder_test(
            EXT_PATH("unit_tests/subghz/gangqi_raw.sub"), SUBGHZ_PROTOCOL_GANGQI_NAME),
        "Test decoder " SUBGHZ_PROTOCOL_GANGQI_NAME " error\r\n");
}

MU_TEST(subghz_decoder_hollarm_test) {
    mu_assert(
        subghz_decoder_test(
            EXT_PATH("unit_tests/subghz/hollarm_raw.sub"), SUBGHZ_PROTOCOL_HOLLARM_NAME),
        "Test decoder " SUBGHZ_PROTOCOL_HOLLARM_NAME " error\r\n");
}

MU_TEST(subghz_decoder_reversrb2_test) {
    mu_assert(
        subghz_decoder_test(
            EXT_PATH("unit_tests/subghz/revers_rb2_raw.sub"), SUBGHZ_PROTOCOL_REVERSRB2_NAME),
        "Test decoder " SUBGHZ_PROTOCOL_REVERSRB2_NAME " error\r\n");
}

MU_TEST(subghz_decoder_hay21_test) {
    mu_assert(
        subghz_decoder_test(
            EXT_PATH("unit_tests/subghz/hay21_raw.sub"), SUBGHZ_PROTOCOL_HAY21_NAME),
        "Test decoder " SUBGHZ_PROTOCOL_HAY21_NAME " error\r\n");
}

//test encoders
MU_TEST(subghz_encoder_princeton_test) {
    mu_assert(
        subghz_encoder_test(EXT_PATH("unit_tests/subghz/princeton.sub")),
        "Test encoder " SUBGHZ_PROTOCOL_PRINCETON_NAME " error\r\n");
}

MU_TEST(subghz_encoder_came_test) {
    mu_assert(
        subghz_encoder_test(EXT_PATH("unit_tests/subghz/came.sub")),
        "Test encoder " SUBGHZ_PROTOCOL_CAME_NAME " error\r\n");
}

MU_TEST(subghz_encoder_came_twee_test) {
    mu_assert(
        subghz_encoder_test(EXT_PATH("unit_tests/subghz/came_twee.sub")),
        "Test encoder " SUBGHZ_PROTOCOL_CAME_TWEE_NAME " error\r\n");
}

MU_TEST(subghz_encoder_gate_tx_test) {
    mu_assert(
        subghz_encoder_test(EXT_PATH("unit_tests/subghz/gate_tx.sub")),
        "Test encoder " SUBGHZ_PROTOCOL_GATE_TX_NAME " error\r\n");
}

MU_TEST(subghz_encoder_nice_flo_test) {
    mu_assert(
        subghz_encoder_test(EXT_PATH("unit_tests/subghz/nice_flo.sub")),
        "Test encoder " SUBGHZ_PROTOCOL_NICE_FLO_NAME " error\r\n");
}

MU_TEST(subghz_encoder_keeloq_test) {
    mu_assert(
        subghz_encoder_test(EXT_PATH("unit_tests/subghz/doorhan.sub")),
        "Test encoder " SUBGHZ_PROTOCOL_KEELOQ_NAME " error\r\n");
}

MU_TEST(subghz_encoder_linear_test) {
    mu_assert(
        subghz_encoder_test(EXT_PATH("unit_tests/subghz/linear.sub")),
        "Test encoder " SUBGHZ_PROTOCOL_LINEAR_NAME " error\r\n");
}

MU_TEST(subghz_encoder_linear_delta3_test) {
    mu_assert(
        subghz_encoder_test(EXT_PATH("unit_tests/subghz/linear_delta3.sub")),
        "Test encoder " SUBGHZ_PROTOCOL_LINEAR_DELTA3_NAME " error\r\n");
}

MU_TEST(subghz_encoder_megacode_test) {
    mu_assert(
        subghz_encoder_test(EXT_PATH("unit_tests/subghz/megacode.sub")),
        "Test encoder " SUBGHZ_PROTOCOL_MEGACODE_NAME " error\r\n");
}

MU_TEST(subghz_encoder_holtek_test) {
    mu_assert(
        subghz_encoder_test(EXT_PATH("unit_tests/subghz/holtek.sub")),
        "Test encoder " SUBGHZ_PROTOCOL_HOLTEK_NAME " error\r\n");
}

MU_TEST(subghz_encoder_secplus_v1_test) {
    mu_assert(
        subghz_encoder_test(EXT_PATH("unit_tests/subghz/security_pls_1_0.sub")),
        "Test encoder " SUBGHZ_PROTOCOL_SECPLUS_V1_NAME " error\r\n");
}

MU_TEST(subghz_encoder_secplus_v2_test) {
    mu_assert(
        subghz_encoder_test(EXT_PATH("unit_tests/subghz/security_pls_2_0.sub")),
        "Test encoder " SUBGHZ_PROTOCOL_SECPLUS_V2_NAME " error\r\n");
}

MU_TEST(subghz_encoder_power_smart_test) {
    mu_assert(
        subghz_encoder_test(EXT_PATH("unit_tests/subghz/power_smart.sub")),
        "Test encoder " SUBGHZ_PROTOCOL_POWER_SMART_NAME " error\r\n");
}

MU_TEST(subghz_encoder_marantec_test) {
    mu_assert(
        subghz_encoder_test(EXT_PATH("unit_tests/subghz/marantec.sub")),
        "Test encoder " SUBGHZ_PROTOCOL_MARANTEC_NAME " error\r\n");
}

MU_TEST(subghz_encoder_bett_test) {
    mu_assert(
        subghz_encoder_test(EXT_PATH("unit_tests/subghz/bett.sub")),
        "Test encoder " SUBGHZ_PROTOCOL_BETT_NAME " error\r\n");
}

MU_TEST(subghz_encoder_doitrand_test) {
    mu_assert(
        subghz_encoder_test(EXT_PATH("unit_tests/subghz/doitrand.sub")),
        "Test encoder " SUBGHZ_PROTOCOL_DOITRAND_NAME " error\r\n");
}

MU_TEST(subghz_encoder_phoenix_v2_test) {
    mu_assert(
        subghz_encoder_test(EXT_PATH("unit_tests/subghz/phoenix_v2.sub")),
        "Test encoder " SUBGHZ_PROTOCOL_PHOENIX_V2_NAME " error\r\n");
}

MU_TEST(subghz_encoder_honeywell_wdb_test) {
    mu_assert(
        subghz_encoder_test(EXT_PATH("unit_tests/subghz/honeywell_wdb.sub")),
        "Test encoder " SUBGHZ_PROTOCOL_HONEYWELL_WDB_NAME " error\r\n");
}

MU_TEST(subghz_encoder_magellan_test) {
    mu_assert(
        subghz_encoder_test(EXT_PATH("unit_tests/subghz/magellan.sub")),
        "Test encoder " SUBGHZ_PROTOCOL_MAGELLAN_NAME " error\r\n");
}

MU_TEST(subghz_encoder_intertechno_v3_test) {
    mu_assert(
        subghz_encoder_test(EXT_PATH("unit_tests/subghz/intertechno_v3.sub")),
        "Test encoder " SUBGHZ_PROTOCOL_INTERTECHNO_V3_NAME " error\r\n");
}

MU_TEST(subghz_encoder_clemsa_test) {
    mu_assert(
        subghz_encoder_test(EXT_PATH("unit_tests/subghz/clemsa.sub")),
        "Test encoder " SUBGHZ_PROTOCOL_CLEMSA_NAME " error\r\n");
}

MU_TEST(subghz_encoder_ansonic_test) {
    mu_assert(
        subghz_encoder_test(EXT_PATH("unit_tests/subghz/ansonic.sub")),
        "Test encoder " SUBGHZ_PROTOCOL_ANSONIC_NAME " error\r\n");
}

MU_TEST(subghz_encoder_smc5326_test) {
    mu_assert(
        subghz_encoder_test(EXT_PATH("unit_tests/subghz/smc5326.sub")),
        "Test encoder " SUBGHZ_PROTOCOL_SMC5326_NAME " error\r\n");
}

MU_TEST(subghz_encoder_holtek_ht12x_test) {
    mu_assert(
        subghz_encoder_test(EXT_PATH("unit_tests/subghz/holtek_ht12x.sub")),
        "Test encoder " SUBGHZ_PROTOCOL_HOLTEK_HT12X_NAME " error\r\n");
}

MU_TEST(subghz_encoder_dooya_test) {
    mu_assert(
        subghz_encoder_test(EXT_PATH("unit_tests/subghz/dooya.sub")),
        "Test encoder " SUBGHZ_PROTOCOL_DOOYA_NAME " error\r\n");
}

MU_TEST(subghz_encoder_mastercode_test) {
    mu_assert(
        subghz_encoder_test(EXT_PATH("unit_tests/subghz/mastercode.sub")),
        "Test encoder " SUBGHZ_PROTOCOL_MASTERCODE_NAME " error\r\n");
}

MU_TEST(subghz_encoder_dickert_test) {
    mu_assert(
        subghz_encoder_test(EXT_PATH("unit_tests/subghz/dickert_mahs.sub")),
        "Test encoder " SUBGHZ_PROTOCOL_DICKERT_MAHS_NAME " error\r\n");
}

MU_TEST(subghz_encoder_legrand_test) {
    mu_assert(
        subghz_encoder_test(EXT_PATH("unit_tests/subghz/legrand.sub")),
        "Test encoder " SUBGHZ_PROTOCOL_LEGRAND_NAME " error\r\n");
}

MU_TEST(subghz_encoder_feron_test) {
    mu_assert(
        subghz_encoder_test(EXT_PATH("unit_tests/subghz/feron.sub")),
        "Test encoder " SUBGHZ_PROTOCOL_FERON_NAME " error\r\n");
}

MU_TEST(subghz_encoder_gangqi_test) {
    mu_assert(
        subghz_encoder_test(EXT_PATH("unit_tests/subghz/gangqi.sub")),
        "Test encoder " SUBGHZ_PROTOCOL_GANGQI_NAME " error\r\n");
}

MU_TEST(subghz_encoder_hollarm_test) {
    mu_assert(
        subghz_encoder_test(EXT_PATH("unit_tests/subghz/hollarm.sub")),
        "Test encoder " SUBGHZ_PROTOCOL_HOLLARM_NAME " error\r\n");
}

MU_TEST(subghz_encoder_reversrb2_test) {
    mu_assert(
        subghz_encoder_test(EXT_PATH("unit_tests/subghz/revers_rb2.sub")),
        "Test encoder " SUBGHZ_PROTOCOL_REVERSRB2_NAME " error\r\n");
}

MU_TEST(subghz_encoder_roger_test) {
    mu_assert(
        subghz_encoder_test(EXT_PATH("unit_tests/subghz/roger.sub")),
        "Test encoder " SUBGHZ_PROTOCOL_ROGER_NAME " error\r\n");
}

MU_TEST(subghz_encoder_marantec24_test) {
    mu_assert(
        subghz_encoder_test(EXT_PATH("unit_tests/subghz/marantec24.sub")),
        "Test encoder " SUBGHZ_PROTOCOL_MARANTEC24_NAME " error\r\n");
}

/* Decoders that live in SD card plugins (applications/main/subghz/plugins). First verify
 * Option C (subghz_environment_load_plugins / unload_plugins) loads the built-in and plugin
 * protocols cleanly, then load the 7 Part 1 bundles directly so ws2/ws3 fit in heap alongside
 * the firmware protocols and verify all 29 decoders do not trip over each other. */

#define SUBGHZ_TEST_PLUGIN_COUNT 7

static const char* const subghz_test_plugin_files[SUBGHZ_TEST_PLUGIN_COUNT] = {
    SUBGHZ_TEST_BUNDLE("ws1"),
    SUBGHZ_TEST_BUNDLE("ws2"),
    SUBGHZ_TEST_BUNDLE("ws3"),
    SUBGHZ_TEST_BUNDLE("tpms"),
    SUBGHZ_TEST_BUNDLE("x10"),
    SUBGHZ_TEST_BUNDLE("pager"),
    SUBGHZ_TEST_BUNDLE("bisecur"),
};

typedef struct {
    PluginManager* managers[SUBGHZ_TEST_PLUGIN_COUNT];
    const SubGhzProtocol** items;
    SubGhzProtocolRegistry registry;
    SubGhzEnvironment* environment;
    SubGhzReceiver* receiver;
    // What the receiver reported
    const char* expect_name;
    uint16_t expect_count;
    uint16_t other_count;
} SubGhzTestPluginSet;

static void subghz_test_plugin_rx_callback(
    SubGhzReceiver* receiver,
    SubGhzProtocolDecoderBase* decoder_base,
    void* context) {
    SubGhzTestPluginSet* set = context;
    if(strcmp(decoder_base->protocol->name, set->expect_name) == 0) {
        set->expect_count++;
    } else {
        set->other_count++;
    }
    subghz_receiver_reset(receiver);
}

static SubGhzTestPluginSet* subghz_test_plugin_set_alloc(void) {
    SubGhzTestPluginSet* set = malloc(sizeof(SubGhzTestPluginSet));
    memset(set, 0, sizeof(SubGhzTestPluginSet));

    size_t count = subghz_protocol_registry_count(&subghz_protocol_registry);
    const SubGhzProtocolPlugin* plugins[SUBGHZ_TEST_PLUGIN_COUNT] = {0};
    // The library in the module slot has them all, then there is nothing to load
    const bool built_in =
        subghz_protocol_registry_get_by_name(&subghz_protocol_registry, "Bresser-3CH") != NULL;
    for(size_t i = 0; i < SUBGHZ_TEST_PLUGIN_COUNT && !built_in; i++) {
        plugins[i] = subghz_test_bundle_load(&set->managers[i], subghz_test_plugin_files[i]);
        if(plugins[i]) count += plugins[i]->count;
    }

    set->items = malloc(count * sizeof(SubGhzProtocol*));
    size_t n = 0;
    for(size_t i = 0; i < subghz_protocol_registry_count(&subghz_protocol_registry); i++) {
        set->items[n++] = subghz_protocol_registry_get_by_index(&subghz_protocol_registry, i);
    }
    for(size_t i = 0; i < SUBGHZ_TEST_PLUGIN_COUNT; i++) {
        if(!plugins[i]) continue;
        for(size_t j = 0; j < plugins[i]->count; j++) {
            set->items[n++] = plugins[i]->items[j];
        }
    }
    const SubGhzProtocolRegistry registry = {.items = set->items, .size = n};
    memcpy(&set->registry, &registry, sizeof(registry));

    set->environment = subghz_environment_alloc();
    subghz_environment_set_protocol_registry(set->environment, &set->registry);
    set->receiver = subghz_receiver_alloc_init(set->environment);
    subghz_receiver_set_filter(set->receiver, SubGhzProtocolFlag_Decodable);
    subghz_receiver_set_rx_callback(set->receiver, subghz_test_plugin_rx_callback, set);
    return set;
}

static void subghz_test_plugin_set_free(SubGhzTestPluginSet* set) {
    // The receiver first: its decoders run code from the plugins
    subghz_receiver_free(set->receiver);
    subghz_environment_free(set->environment);
    for(size_t i = 0; i < SUBGHZ_TEST_PLUGIN_COUNT; i++) {
        if(set->managers[i]) plugin_manager_free(set->managers[i]);
    }
    free(set->items);
    free(set);
}

static bool subghz_test_plugin_has_protocol(SubGhzTestPluginSet* set, const char* name) {
    return subghz_receiver_search_decoder_base_by_name(set->receiver, name) != NULL;
}

// Feeds a RAW capture to every decoder and reports whether `name` decoded it
static bool
    subghz_test_plugin_decode(SubGhzTestPluginSet* set, const char* path, const char* name) {
    set->expect_name = name;
    set->expect_count = 0;
    set->other_count = 0;
    subghz_receiver_reset(set->receiver);
    uint32_t test_start = furi_get_tick();

    SubGhzFileEncoderWorker* worker = subghz_file_encoder_worker_alloc();
    if(subghz_file_encoder_worker_start(worker, path, NULL)) {
        // the worker needs a file in order to open and read part of the file
        furi_delay_ms(100);
        while(furi_get_tick() - test_start < TEST_TIMEOUT) {
            LevelDuration level_duration = subghz_file_encoder_worker_get_level_duration(worker);
            if(level_duration_is_reset(level_duration)) break;
            // Yield, to load data inside the worker
            furi_thread_yield();
            subghz_receiver_decode(
                set->receiver,
                level_duration_get_level(level_duration),
                level_duration_get_duration(level_duration));
        }
        furi_delay_ms(10);
    }
    if(subghz_file_encoder_worker_is_running(worker)) {
        subghz_file_encoder_worker_stop(worker);
    }
    subghz_file_encoder_worker_free(worker);
    FURI_LOG_D(TAG, "%s: %d decoded, %d by others", name, set->expect_count, set->other_count);
    return set->expect_count > 0;
}

MU_TEST(subghz_plugins_decoders_test) {
    // Verify Option C helper loads moved protocols and unloads cleanly
    SubGhzEnvironment* env = subghz_environment_alloc();
    mu_assert(subghz_environment_load_plugins(env), "subghz_environment_load_plugins failed");
    const SubGhzProtocolRegistry* reg = subghz_environment_get_protocol_registry(env);
    mu_assert(subghz_protocol_registry_get_by_name(reg, "KeeLoq"), "firmware protocol missing");
    mu_assert(subghz_protocol_registry_get_by_name(reg, "Princeton"), "remote plugins missing");
    mu_assert(subghz_protocol_registry_get_by_name(reg, "Ansonic"), "FM remote plugin missing");
    mu_assert(subghz_protocol_registry_get_by_name(reg, "Holtek_HT12X"), "AM/FM plugin missing");
    subghz_environment_unload_plugins(env);
    mu_assert(
        subghz_protocol_registry_count(subghz_environment_get_protocol_registry(env)) ==
            subghz_protocol_registry_count(&subghz_protocol_registry),
        "unload did not restore built-in registry");
    subghz_environment_free(env);

    SubGhzTestPluginSet* set = subghz_test_plugin_set_alloc();

    // Every one of the 29 decoders is there, plus the firmware ones
    static const char* const names[] = {
        "inFactory-TH",  "ThermoPRO-TX4",  "Nexus-TH",    "GT-WT02",         "GT-WT03",
        "Acurite-606TX", "Acurite-609TXC", "Acurite-986", "Bresser-3CH",     "LaCrosse_TX",
        "TX141THBv2",    "Oregon2",        "Oregon3",     "Acurite 592TXR",  "Ambient_Weather",
        "Solight TE44",  "Auriol HG06061", "Oregon-v1",   "TX8300",          "Wendox W6726",
        "Auriol AHFL",   "Kedsum-TH",      "EMOS E601x",  "Acurite 5n1",     "Vauno-EN8822C",
        "Schrader GG4",  "POCSAG",         "X10",         "Hormann BiSecur",
    };
    for(size_t i = 0; i < COUNT_OF(names); i++) {
        mu_assert(subghz_test_plugin_has_protocol(set, names[i]), names[i]);
    }
    mu_assert(subghz_test_plugin_has_protocol(set, "KeeLoq"), "firmware protocols are missing");

    mu_check(subghz_test_plugin_decode(
        set, EXT_PATH("unit_tests/subghz/bresser_3ch_raw.sub"), "Bresser-3CH"));
    mu_check(subghz_test_plugin_decode(
        set, EXT_PATH("unit_tests/subghz/bresser_3ch_v0_raw.sub"), "Bresser-3CH"));
    mu_check(subghz_test_plugin_decode(
        set, EXT_PATH("unit_tests/subghz/solight_te44_raw.sub"), "Solight TE44"));
    mu_check(subghz_test_plugin_decode(
        set, EXT_PATH("unit_tests/subghz/vauno_en8822c_raw.sub"), "Vauno-EN8822C"));
    mu_check(subghz_test_plugin_decode(
        set, EXT_PATH("unit_tests/subghz/acurite_592txr.sub"), "Acurite 592TXR"));
    mu_check(subghz_test_plugin_decode(
        set, EXT_PATH("unit_tests/subghz/hormann_bisecur_1C84A55B_raw.sub"), "Hormann BiSecur"));

    subghz_test_plugin_set_free(set);
}

static void subghz_test_assert_btn_table(
    const SubGhzCustomBtnMap* table,
    size_t count,
    bool use_inline,
    uint8_t orig,
    uint8_t exp_up,
    uint8_t exp_down,
    uint8_t exp_left,
    uint8_t exp_right) {
    const uint8_t expected[5] = {orig, exp_up, exp_down, exp_left, exp_right};
    subghz_custom_btns_reset();
    subghz_custom_btn_set_max(4);
    subghz_custom_btn_set_original(orig);

    for(uint8_t btn_id = SUBGHZ_CUSTOM_BTN_OK; btn_id <= SUBGHZ_CUSTOM_BTN_RIGHT; btn_id++) {
        subghz_custom_btn_set(btn_id);
        uint8_t actual = use_inline ? subghz_custom_btn_remap_inline(table, count) :
                                      subghz_custom_btn_remap(table, count);
        mu_assert_int_eq(expected[btn_id], actual);
    }
}

MU_TEST(subghz_custom_btn_remap_test) {
    // Shared {0x1, 0x2, 0x4, 0x8} table (Jarolift, Somfy Telis)
    subghz_test_assert_btn_table(
        subghz_custom_btn_map_1_2_4_8,
        COUNT_OF(subghz_custom_btn_map_1_2_4_8),
        false,
        0x1,
        0x2,
        0x4,
        0x8,
        0x1);
    subghz_test_assert_btn_table(
        subghz_custom_btn_map_1_2_4_8,
        COUNT_OF(subghz_custom_btn_map_1_2_4_8),
        false,
        0x2,
        0x1,
        0x4,
        0x8,
        0x2);
    subghz_test_assert_btn_table(
        subghz_custom_btn_map_1_2_4_8,
        COUNT_OF(subghz_custom_btn_map_1_2_4_8),
        false,
        0x4,
        0x1,
        0x2,
        0x8,
        0x4);
    subghz_test_assert_btn_table(
        subghz_custom_btn_map_1_2_4_8,
        COUNT_OF(subghz_custom_btn_map_1_2_4_8),
        false,
        0x8,
        0x1,
        0x4,
        0x2,
        0x8);
    // Unmatched code falls back to original
    subghz_test_assert_btn_table(
        subghz_custom_btn_map_1_2_4_8,
        COUNT_OF(subghz_custom_btn_map_1_2_4_8),
        false,
        0x99,
        0x99,
        0x99,
        0x99,
        0x99);

    // Shared {0x1, 0x2, 0x4, 0x8, 0x3} table (Nice Flor-S, Phoenix V2)
    subghz_test_assert_btn_table(
        subghz_custom_btn_map_1_2_4_8_3,
        COUNT_OF(subghz_custom_btn_map_1_2_4_8_3),
        false,
        0x1,
        0x2,
        0x4,
        0x8,
        0x3);
    subghz_test_assert_btn_table(
        subghz_custom_btn_map_1_2_4_8_3,
        COUNT_OF(subghz_custom_btn_map_1_2_4_8_3),
        false,
        0x3,
        0x1,
        0x4,
        0x8,
        0x2);
    subghz_test_assert_btn_table(
        subghz_custom_btn_map_1_2_4_8_3,
        COUNT_OF(subghz_custom_btn_map_1_2_4_8_3),
        false,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00);

    // 0x00 as valid original and mapped button code (Beninca ARC)
    static const SubGhzCustomBtnMap beninca_table[] = {
        {0x02, {0x04, 0x00, 0x02, 0x02}},
        {0x04, {0x02, 0x00, 0x04, 0x04}},
        {0x00, {0x04, 0x02, 0x00, 0x00}},
    };
    subghz_test_assert_btn_table(
        beninca_table, COUNT_OF(beninca_table), false, 0x00, 0x04, 0x02, 0x00, 0x00);
    subghz_test_assert_btn_table(
        beninca_table, COUNT_OF(beninca_table), false, 0x02, 0x04, 0x00, 0x02, 0x02);
    subghz_test_assert_btn_table(
        beninca_table, COUNT_OF(beninca_table), false, 0x04, 0x02, 0x00, 0x04, 0x04);

    // 0xFF as valid original and mapped button code (Alutech AT-4N)
    static const SubGhzCustomBtnMap alutech_table[] = {
        {0x11, {0x22, 0x44, 0x33, 0xFF}},
        {0xFF, {0x11, 0x44, 0x33, 0x22}},
    };
    subghz_test_assert_btn_table(
        alutech_table, COUNT_OF(alutech_table), false, 0x11, 0x22, 0x44, 0x33, 0xFF);
    subghz_test_assert_btn_table(
        alutech_table, COUNT_OF(alutech_table), false, 0xFF, 0x11, 0x44, 0x33, 0x22);

    // Extended helper with per-direction fallback and dynamic code substitution (KeeLoq)
    static const SubGhzCustomBtnMap keeloq_table[] = {
        {0x1, {0x2, 0x4, 0x8, 0xFF}},
        {0x4, {0x1, 0xFF, 0x8, 0x2}},
        {0x9, {0x2, 0x4, 0x6, 0xFF}},
    };
    static const uint8_t keeloq_fallback[4] = {0x1, 0x4, 0x8, 0xFF};

    subghz_custom_btns_reset();
    subghz_custom_btn_set_max(4);
    subghz_custom_btn_set_original(0x4);
    subghz_custom_btn_set(SUBGHZ_CUSTOM_BTN_OK);
    mu_assert_int_eq(
        0x4,
        subghz_custom_btn_remap_ext(
            keeloq_table, COUNT_OF(keeloq_table), keeloq_fallback, 0xFF, 0xF));
    subghz_custom_btn_set(SUBGHZ_CUSTOM_BTN_DOWN);
    mu_assert_int_eq(
        0xF,
        subghz_custom_btn_remap_ext(
            keeloq_table, COUNT_OF(keeloq_table), keeloq_fallback, 0xFF, 0xF));
    subghz_custom_btn_set(SUBGHZ_CUSTOM_BTN_RIGHT);
    mu_assert_int_eq(
        0x2,
        subghz_custom_btn_remap_ext(
            keeloq_table, COUNT_OF(keeloq_table), keeloq_fallback, 0xFF, 0xF));

    // KeeLoq unmatched original hits per-direction fallback including dynamic RIGHT
    subghz_custom_btn_set_original(0x5);
    subghz_custom_btn_set(SUBGHZ_CUSTOM_BTN_UP);
    mu_assert_int_eq(
        0x1,
        subghz_custom_btn_remap_ext(
            keeloq_table, COUNT_OF(keeloq_table), keeloq_fallback, 0xFF, 0xB));
    subghz_custom_btn_set(SUBGHZ_CUSTOM_BTN_DOWN);
    mu_assert_int_eq(
        0x4,
        subghz_custom_btn_remap_ext(
            keeloq_table, COUNT_OF(keeloq_table), keeloq_fallback, 0xFF, 0xB));
    subghz_custom_btn_set(SUBGHZ_CUSTOM_BTN_LEFT);
    mu_assert_int_eq(
        0x8,
        subghz_custom_btn_remap_ext(
            keeloq_table, COUNT_OF(keeloq_table), keeloq_fallback, 0xFF, 0xB));
    subghz_custom_btn_set(SUBGHZ_CUSTOM_BTN_RIGHT);
    mu_assert_int_eq(
        0xB,
        subghz_custom_btn_remap_ext(
            keeloq_table, COUNT_OF(keeloq_table), keeloq_fallback, 0xFF, 0xB));

    // Inline helper for SD plugins: Princeton dual encoding groups
    static const SubGhzCustomBtnMap princeton_table[] = {
        {0x1, {0x2, 0x4, 0x8, 0xF}},
        {0xF, {0x2, 0x1, 0x4, 0x8}},
        {0x30, {0xC0, 0xF3, 0xFC, 0x30}},
        {0xFC, {0xC0, 0xF3, 0x30, 0xFC}},
    };
    subghz_test_assert_btn_table(
        princeton_table, COUNT_OF(princeton_table), true, 0x1, 0x2, 0x4, 0x8, 0xF);
    subghz_test_assert_btn_table(
        princeton_table, COUNT_OF(princeton_table), true, 0xF, 0x2, 0x1, 0x4, 0x8);
    subghz_test_assert_btn_table(
        princeton_table, COUNT_OF(princeton_table), true, 0x30, 0xC0, 0xF3, 0xFC, 0x30);
    subghz_test_assert_btn_table(
        princeton_table, COUNT_OF(princeton_table), true, 0xFC, 0xC0, 0xF3, 0x30, 0xFC);
    subghz_test_assert_btn_table(
        princeton_table, COUNT_OF(princeton_table), true, 0x77, 0x77, 0x77, 0x77, 0x77);

    subghz_custom_btns_reset();
}

static bool subghz_test_str_ends_with(const char* str, const char* suffix) {
    size_t str_len = strlen(str);
    size_t suffix_len = strlen(suffix);
    if(suffix_len > str_len) {
        return false;
    }
    return strcmp(str + (str_len - suffix_len), suffix) == 0;
}

MU_TEST(subghz_receiver_row_display_test) {
    Gui* gui = furi_record_open(RECORD_GUI);
    Canvas* canvas = gui_direct_draw_acquire(gui);
    canvas_set_font(canvas, FontSecondary);

    FuriString* formatted = furi_string_alloc();
    FuriString* fitted = furi_string_alloc();

    // Compact label formatting for long protocol names with 32-bit and 64-bit keys
    subghz_receiver_row_format_item(formatted, "KingGates Stylo4k", 0x1A2B3C4DULL);
    mu_assert_string_eq("Stylo4k 1A2B3C4D", furi_string_get_cstr(formatted));

    subghz_receiver_row_format_item(formatted, "Security+ 2.0", 0x123456789ABCDEF0ULL);
    mu_assert_string_eq("Sec+2 123456789ABCDEF0", furi_string_get_cstr(formatted));

    // Signals without a Key field (data == 0) preserve the full protocol name
    subghz_receiver_row_format_item(formatted, "Allstar Firefly", 0);
    mu_assert_string_eq("Allstar Firefly", furi_string_get_cstr(formatted));

    static const size_t widths[] = {104, 111};
    for(size_t w = 0; w < COUNT_OF(widths); w++) {
        const size_t max_w = widths[w];

        // Long protocol name + 32-bit hex key preserves full trailing key
        subghz_receiver_row_fit(canvas, fitted, "VeryLongProtocolName 1A2B3C4D", 0, max_w);
        mu_assert(
            canvas_string_width(canvas, furi_string_get_cstr(fitted)) <= max_w,
            "Long protocol + 32-bit key overflowed");
        mu_assert(
            subghz_test_str_ends_with(furi_string_get_cstr(fitted), "1A2B3C4D"),
            "32-bit key suffix was clipped");

        // Long protocol name + 64-bit hex key without repeats preserves trailing key digits
        subghz_receiver_row_format_item(formatted, "KingGates Stylo4k", 0x123456789ABCDEF0ULL);
        subghz_receiver_row_fit(canvas, fitted, furi_string_get_cstr(formatted), 0, max_w);
        mu_assert(
            canvas_string_width(canvas, furi_string_get_cstr(fitted)) <= max_w,
            "64-bit key row overflowed");
        mu_assert(
            subghz_test_str_ends_with(furi_string_get_cstr(fitted), "9ABCDEF0"),
            "64-bit key trailing digits were clipped");

        // Long protocol name + 64-bit hex key + repeat counter preserves repeat prefix and trailing key
        subghz_receiver_row_fit(canvas, fitted, furi_string_get_cstr(formatted), 11, max_w);
        mu_assert(
            canvas_string_width(canvas, furi_string_get_cstr(fitted)) <= max_w,
            "64-bit key row with repeats overflowed");
        mu_assert(
            strncmp(furi_string_get_cstr(fitted), "x12: ", 5) == 0, "Repeat prefix was lost");
        mu_assert(
            subghz_test_str_ends_with(furi_string_get_cstr(fitted), "9ABCDEF0"),
            "64-bit key trailing digits with repeats were clipped");

        // Unshortened long protocol + 64-bit key + repeat counter
        subghz_receiver_row_fit(
            canvas, fitted, "CustomVeryLongProtocolName 123456789ABCDEF0", 3, max_w);
        mu_assert(
            canvas_string_width(canvas, furi_string_get_cstr(fitted)) <= max_w,
            "Unshortened long protocol + 64-bit key overflowed");
        mu_assert(
            strncmp(furi_string_get_cstr(fitted), "x4: ", 4) == 0,
            "Repeat prefix was lost on unshortened protocol");
        mu_assert(
            subghz_test_str_ends_with(furi_string_get_cstr(fitted), "9ABCDEF0"),
            "Trailing key digits lost on unshortened protocol");

        // get_string_brief formats (Hormann BiSecur) render without overflow
        subghz_receiver_row_fit(canvas, fitted, "HBS 1C84A55B:A1B2", 2, max_w);
        mu_assert(
            canvas_string_width(canvas, furi_string_get_cstr(fitted)) <= max_w,
            "HBS brief row overflowed");
        mu_assert(
            subghz_test_str_ends_with(furi_string_get_cstr(fitted), "A1B2"),
            "HBS brief trailing ID was clipped");

        subghz_receiver_row_fit(canvas, fitted, "HBS Bad checksum", 2, max_w);
        mu_assert(
            canvas_string_width(canvas, furi_string_get_cstr(fitted)) <= max_w,
            "HBS bad checksum row overflowed");

        // Signal without Key field uses standard right-side fitting
        subghz_receiver_row_fit(canvas, fitted, "Allstar Firefly", 0, max_w);
        mu_assert(
            canvas_string_width(canvas, furi_string_get_cstr(fitted)) <= max_w,
            "No-key row overflowed");
        mu_assert_string_eq("Allstar Firefly", furi_string_get_cstr(fitted));
    }

    furi_string_free(fitted);
    furi_string_free(formatted);
    gui_direct_draw_release(gui);
    furi_record_close(RECORD_GUI);
}

typedef struct {
    SubGhzProtocolDecoderBase base;
    uint32_t hash;
    char label[24];
} SubGhzTestHistoryDecoder;

static uint32_t subghz_test_history_get_hash_data_long(void* context) {
    SubGhzTestHistoryDecoder* dec = context;
    return dec->hash;
}

static void subghz_test_history_get_string_brief(void* context, FuriString* output) {
    SubGhzTestHistoryDecoder* dec = context;
    furi_string_set(output, dec->label);
}

static SubGhzProtocolStatus subghz_test_history_serialize(
    void* context,
    FlipperFormat* flipper_format,
    SubGhzRadioPreset* preset) {
    UNUSED(context);
    UNUSED(flipper_format);
    UNUSED(preset);
    return SubGhzProtocolStatusOk;
}

static const SubGhzProtocolDecoder subghz_test_history_decoder_vtable = {
    .alloc = NULL,
    .free = NULL,
    .feed = NULL,
    .reset = NULL,
    .get_hash_data = NULL,
    .get_hash_data_long = subghz_test_history_get_hash_data_long,
    .serialize = subghz_test_history_serialize,
    .deserialize = NULL,
    .get_string = NULL,
    .get_string_brief = subghz_test_history_get_string_brief,
};

static const SubGhzProtocol subghz_test_history_proto_a = {
    .name = "TestProtoA",
    .type = SubGhzProtocolTypeStatic,
    .flag = SubGhzProtocolFlag_Decodable,
    .decoder = &subghz_test_history_decoder_vtable,
};

static const SubGhzProtocol subghz_test_history_proto_b = {
    .name = "TestProtoB",
    .type = SubGhzProtocolTypeDynamic,
    .flag = SubGhzProtocolFlag_Decodable,
    .decoder = &subghz_test_history_decoder_vtable,
};

static bool subghz_test_history_add(
    SubGhzHistory* history,
    const SubGhzProtocol* protocol,
    uint32_t hash,
    const char* label) {
    SubGhzTestHistoryDecoder dec = {
        .base = {.protocol = protocol},
        .hash = hash,
    };
    snprintf(dec.label, sizeof(dec.label), "%s", label);

    SubGhzRadioPreset preset = {
        .frequency = 433920000,
        .name = furi_string_alloc_set("AM650"),
    };

    // Bypass the 600-tick live debounce so synthetic duplicate entries are always stored.
    history->code_last_hash_data = hash ^ 1U;
    history->last_update_timestamp = 0;

    bool added = subghz_history_add_to_history(history, &dec, &preset);
    furi_string_free(preset.name);
    return added;
}

MU_TEST(subghz_history_dedup_test) {
    size_t heap_before = memmgr_get_free_heap();

    SubGhzHistory* history = subghz_history_alloc();
    FuriString* item_str = furi_string_alloc();

    // 1. Empty history
    subghz_history_remove_duplicates(history);
    mu_assert_int_eq(0, subghz_history_get_item(history));

    // 2. Single item
    mu_assert(
        subghz_test_history_add(history, &subghz_test_history_proto_a, 0x11111111, "S0"),
        "Add single item failed");
    subghz_history_remove_duplicates(history);
    mu_assert_int_eq(1, subghz_history_get_item(history));
    mu_assert_int_eq(0x11111111, subghz_history_get_hash_data(history, 0));

    // 3. All unique items preserve count and order
    subghz_history_reset(history);
    for(uint32_t i = 0; i < 10; i++) {
        char buf[16];
        snprintf(buf, sizeof(buf), "U%lu", (unsigned long)i);
        mu_assert(
            subghz_test_history_add(history, &subghz_test_history_proto_a, 0x1000U + i, buf),
            "Add unique item failed");
    }
    subghz_history_remove_duplicates(history);
    mu_assert_int_eq(10, subghz_history_get_item(history));
    for(uint16_t i = 0; i < 10; i++) {
        mu_assert_int_eq(0x1000U + i, subghz_history_get_hash_data(history, i));
    }

    // 4. Repeated (hash_data, protocol) pairs keep latest occurrence and relative order
    subghz_history_reset(history);
    mu_assert(
        subghz_test_history_add(history, &subghz_test_history_proto_a, 0xAAAA, "A0"),
        "Add A0 failed");
    mu_assert(
        subghz_test_history_add(history, &subghz_test_history_proto_a, 0xBBBB, "B0"),
        "Add B0 failed");
    mu_assert(
        subghz_test_history_add(history, &subghz_test_history_proto_a, 0xAAAA, "A1"),
        "Add A1 failed");
    mu_assert(
        subghz_test_history_add(history, &subghz_test_history_proto_a, 0xCCCC, "C0"),
        "Add C0 failed");
    mu_assert(
        subghz_test_history_add(history, &subghz_test_history_proto_a, 0xBBBB, "B1"),
        "Add B1 failed");
    mu_assert(
        subghz_test_history_add(history, &subghz_test_history_proto_a, 0xAAAA, "A2"),
        "Add A2 failed");

    subghz_history_remove_duplicates(history);
    mu_assert_int_eq(3, subghz_history_get_item(history));

    mu_assert_int_eq(0xCCCC, subghz_history_get_hash_data(history, 0));
    mu_assert_int_eq(0, subghz_history_get_repeats(history, 0));
    subghz_history_get_text_item_menu(history, item_str, 0);
    mu_assert_string_eq("C0", furi_string_get_cstr(item_str));

    mu_assert_int_eq(0xBBBB, subghz_history_get_hash_data(history, 1));
    mu_assert_int_eq(1, subghz_history_get_repeats(history, 1));
    subghz_history_get_text_item_menu(history, item_str, 1);
    mu_assert_string_eq("B1", furi_string_get_cstr(item_str));

    mu_assert_int_eq(0xAAAA, subghz_history_get_hash_data(history, 2));
    mu_assert_int_eq(2, subghz_history_get_repeats(history, 2));
    subghz_history_get_text_item_menu(history, item_str, 2);
    mu_assert_string_eq("A2", furi_string_get_cstr(item_str));

    // 5. Identical hash_data with different protocol pointers are kept independently
    subghz_history_reset(history);
    mu_assert(
        subghz_test_history_add(history, &subghz_test_history_proto_a, 0x00000000, "A_zero_0"),
        "Add A_zero_0 failed");
    mu_assert(
        subghz_test_history_add(history, &subghz_test_history_proto_b, 0x00000000, "B_zero_0"),
        "Add B_zero_0 failed");
    mu_assert(
        subghz_test_history_add(history, &subghz_test_history_proto_a, 0xDEADBEEF, "A_dead_0"),
        "Add A_dead_0 failed");
    mu_assert(
        subghz_test_history_add(history, &subghz_test_history_proto_b, 0xDEADBEEF, "B_dead_0"),
        "Add B_dead_0 failed");
    mu_assert(
        subghz_test_history_add(history, &subghz_test_history_proto_a, 0x00000000, "A_zero_1"),
        "Add A_zero_1 failed");
    mu_assert(
        subghz_test_history_add(history, &subghz_test_history_proto_b, 0xDEADBEEF, "B_dead_1"),
        "Add B_dead_1 failed");

    subghz_history_remove_duplicates(history);
    mu_assert_int_eq(4, subghz_history_get_item(history));

    mu_assert(
        subghz_history_is_protocol(history, 0, &subghz_test_history_proto_b),
        "Expected ProtoB at idx 0");
    mu_assert_int_eq(0x00000000, subghz_history_get_hash_data(history, 0));

    mu_assert(
        subghz_history_is_protocol(history, 1, &subghz_test_history_proto_a),
        "Expected ProtoA at idx 1");
    mu_assert_int_eq(0xDEADBEEF, subghz_history_get_hash_data(history, 1));

    mu_assert(
        subghz_history_is_protocol(history, 2, &subghz_test_history_proto_a),
        "Expected ProtoA at idx 2");
    mu_assert_int_eq(0x00000000, subghz_history_get_hash_data(history, 2));
    mu_assert_int_eq(1, subghz_history_get_repeats(history, 2));

    mu_assert(
        subghz_history_is_protocol(history, 3, &subghz_test_history_proto_b),
        "Expected ProtoB at idx 3");
    mu_assert_int_eq(0xDEADBEEF, subghz_history_get_hash_data(history, 3));
    mu_assert_int_eq(1, subghz_history_get_repeats(history, 3));

    furi_string_free(item_str);
    subghz_history_free(history);

    size_t heap_after = memmgr_get_free_heap();
    mu_assert_int_eq(heap_before, heap_after);
}

MU_TEST(subghz_history_dedup_benchmark_test) {
    size_t heap_before = memmgr_get_free_heap();
    SubGhzHistory* history = subghz_history_alloc();

    const uint16_t unique_keys = 16;
    const uint16_t max_rounds = 10;
    uint16_t rounds_added = 0;

    for(uint16_t r = 0; r < max_rounds; r++) {
        bool round_complete = true;
        for(uint16_t k = 0; k < unique_keys; k++) {
            char label[24];
            snprintf(label, sizeof(label), "K%u_R%u", k, r);
            const SubGhzProtocol* proto = (k & 1U) ? &subghz_test_history_proto_b :
                                                     &subghz_test_history_proto_a;
            if(!subghz_test_history_add(history, proto, 0x50000U + (k / 2U), label)) {
                round_complete = false;
                break;
            }
        }
        if(!round_complete) break;
        rounds_added++;
    }

    uint16_t total_before = subghz_history_get_item(history);
    mu_assert(rounds_added >= 2, "Insufficient heap for dedup benchmark");

    uint32_t start_tick = furi_get_tick();
    subghz_history_remove_duplicates(history);
    uint32_t elapsed_ticks = furi_get_tick() - start_tick;

    uint16_t total_after = subghz_history_get_item(history);
    FURI_LOG_I(
        TAG,
        "SubGhzHistory dedup benchmark: %u -> %u items in %lu ticks",
        total_before,
        total_after,
        (unsigned long)elapsed_ticks);

    mu_assert_int_eq(unique_keys, total_after);
    if(total_before == (uint16_t)(unique_keys * rounds_added)) {
        for(uint16_t k = 0; k < unique_keys; k++) {
            mu_assert_int_eq(rounds_added - 1U, subghz_history_get_repeats(history, k));
        }
    }

    subghz_history_free(history);
    size_t heap_after = memmgr_get_free_heap();
    mu_assert_int_eq(heap_before, heap_after);
}

MU_TEST(subghz_random_test) {
    mu_assert(subghz_decode_random_test(TEST_RANDOM_DIR_NAME), "Random test error\r\n");
}

static void
    subghz_test_128bit_add_keystore_key(SubGhzEnvironment* env, uint16_t type, uint64_t key) {
    SubGhzKeystore* ks = subghz_environment_get_keystore(env);
    SubGhzKey* entry = SubGhzKeyArray_push_raw(*subghz_keystore_get_data(ks));
    entry->name = furi_string_alloc_set("Test");
    entry->key = key;
    entry->type = type;
}

static bool subghz_test_128bit_read_key_data(
    FlipperFormat* ff,
    uint8_t key_bytes[sizeof(uint64_t)],
    uint8_t data_bytes[sizeof(uint64_t)]) {
    if(!flipper_format_rewind(ff)) return false;
    if(!flipper_format_read_hex(ff, "Key", key_bytes, sizeof(uint64_t))) return false;
    if(!flipper_format_rewind(ff)) return false;
    if(!flipper_format_read_hex(ff, "Data", data_bytes, sizeof(uint64_t))) return false;
    return true;
}

static void subghz_test_128bit_protocol_roundtrip(
    const char* protocol_name,
    uint32_t expected_bits,
    uint16_t key_type,
    uint64_t mf_key,
    bool (*create_fn)(void*, FlipperFormat*, SubGhzRadioPreset*),
    bool expect_key_change,
    bool expect_data_change) {
    SubGhzEnvironment* env = subghz_environment_alloc();
    subghz_environment_set_protocol_registry(env, &subghz_protocol_registry);
    subghz_test_128bit_add_keystore_key(env, key_type, mf_key);

    const SubGhzProtocol* protocol = subghz_protocol_registry_get_by_name(
        subghz_environment_get_protocol_registry(env), protocol_name);
    mu_assert(protocol != NULL, "protocol not found in registry");

    SubGhzRadioPreset preset = {
        .frequency = 433920000,
        .name = furi_string_alloc_set("AM650"),
    };

    FlipperFormat* ff = flipper_format_string_alloc();
    FlipperFormat* ff_roundtrip = flipper_format_string_alloc();
    FlipperFormat* ff_bad = flipper_format_string_alloc();
    void* encoder = protocol->encoder->alloc(env);
    void* decoder = protocol->decoder->alloc(env);

    subghz_custom_btns_reset();
    subghz_block_generic_global_reset(NULL);

    // 1. Create data and verify header, Bit, Key, and Data fields
    mu_assert(create_fn(encoder, ff, &preset), "create_data failed");

    uint32_t bits = 0;
    mu_assert(flipper_format_rewind(ff), "rewind after create_data failed");
    mu_assert(flipper_format_read_uint32(ff, "Bit", &bits, 1), "missing Bit");
    mu_assert_int_eq(expected_bits, bits);

    uint8_t key_before[sizeof(uint64_t)] = {0};
    uint8_t data_before[sizeof(uint64_t)] = {0};
    mu_assert(
        subghz_test_128bit_read_key_data(ff, key_before, data_before),
        "missing Key or Data after create_data");

    // 2. Decoder deserialize -> serialize round-trip preserves exact Key and Data bytes
    mu_assert_int_eq(SubGhzProtocolStatusOk, protocol->decoder->deserialize(decoder, ff));
    mu_assert_int_eq(
        SubGhzProtocolStatusOk, protocol->decoder->serialize(decoder, ff_roundtrip, &preset));

    uint8_t key_rt[sizeof(uint64_t)] = {0};
    uint8_t data_rt[sizeof(uint64_t)] = {0};
    mu_assert(
        subghz_test_128bit_read_key_data(ff_roundtrip, key_rt, data_rt),
        "missing Key or Data after decoder serialize");
    mu_assert(memcmp(key_before, key_rt, sizeof(key_before)) == 0, "Key mismatch on round-trip");
    mu_assert(
        memcmp(data_before, data_rt, sizeof(data_before)) == 0, "Data mismatch on round-trip");

    // 3. Decoder deserialize error paths: wrong bit count and missing Data
    uint32_t wrong_bits = expected_bits - 1;
    mu_assert(
        flipper_format_write_header_cstr(ff_bad, SUBGHZ_KEY_FILE_TYPE, SUBGHZ_KEY_FILE_VERSION),
        "write bad header failed");
    mu_assert(flipper_format_write_uint32(ff_bad, "Bit", &wrong_bits, 1), "write wrong Bit");
    mu_assert(
        flipper_format_write_hex(ff_bad, "Key", key_before, sizeof(key_before)), "write bad Key");
    mu_assert_int_eq(
        SubGhzProtocolStatusErrorValueBitCount, protocol->decoder->deserialize(decoder, ff_bad));

    mu_assert(flipper_format_rewind(ff_bad), "rewind bad ff failed");
    mu_assert(flipper_format_update_uint32(ff_bad, "Bit", &expected_bits, 1), "update Bit");
    mu_assert_int_eq(
        SubGhzProtocolStatusErrorParserOthers, protocol->decoder->deserialize(decoder, ff_bad));

    // 4. Encoder deserialize error path when Data is missing
    mu_assert_int_eq(SubGhzProtocolStatusError, protocol->encoder->deserialize(encoder, ff_bad));

    // 5. Encoder deserialize updates rolling-code Key/Data in-place and stays decodable
    subghz_custom_btns_reset();
    subghz_block_generic_global_reset(NULL);
    mu_assert_int_eq(SubGhzProtocolStatusOk, protocol->encoder->deserialize(encoder, ff));

    uint8_t key_after[sizeof(uint64_t)] = {0};
    uint8_t data_after[sizeof(uint64_t)] = {0};
    mu_assert(
        subghz_test_128bit_read_key_data(ff, key_after, data_after),
        "missing Key or Data after encoder update");
    if(expect_key_change) {
        mu_assert(
            memcmp(key_before, key_after, sizeof(key_before)) != 0,
            "expected Key to update on rolling counter increment");
    }
    if(expect_data_change) {
        mu_assert(
            memcmp(data_before, data_after, sizeof(data_before)) != 0,
            "expected Data to update on rolling counter increment");
    }
    mu_assert_int_eq(SubGhzProtocolStatusOk, protocol->decoder->deserialize(decoder, ff));

    protocol->decoder->free(decoder);
    protocol->encoder->free(encoder);
    flipper_format_free(ff_bad);
    flipper_format_free(ff_roundtrip);
    flipper_format_free(ff);
    furi_string_free(preset.name);
    subghz_environment_free(env);
    subghz_custom_btns_reset();
    subghz_block_generic_global_reset(NULL);
}

static bool subghz_test_kinggates_create_wrapper(
    void* encoder,
    FlipperFormat* ff,
    SubGhzRadioPreset* preset) {
    return subghz_protocol_kinggates_stylo_4k_create_data(
        encoder, ff, 0x12345678, 0xE, 0x0042, preset);
}

static bool subghz_test_beninca_arc_create_wrapper(
    void* encoder,
    FlipperFormat* ff,
    SubGhzRadioPreset* preset) {
    return subghz_protocol_beninca_arc_create_data(
        encoder, ff, 0x12345678, 0x02, 0x00000010, preset);
}

static bool subghz_test_jarolift_create_wrapper(
    void* encoder,
    FlipperFormat* ff,
    SubGhzRadioPreset* preset) {
    return subghz_protocol_jarolift_create_data(encoder, ff, 0x021EB600, 0x8, 0x0059, preset);
}

MU_TEST(subghz_kinggates_stylo_4k_128bit_test) {
    subghz_test_128bit_protocol_roundtrip(
        SUBGHZ_PROTOCOL_KINGGATES_STYLO_4K_NAME,
        89,
        KEELOQ_LEARNING_SIMPLE_KINGGATES,
        0x0123456789ABCDEFULL,
        subghz_test_kinggates_create_wrapper,
        false,
        true);
}

MU_TEST(subghz_beninca_arc_128bit_test) {
    subghz_test_128bit_protocol_roundtrip(
        SUBGHZ_PROTOCOL_BENINCA_ARC_NAME,
        128,
        9u,
        0x0123456789ABCDEFULL,
        subghz_test_beninca_arc_create_wrapper,
        true,
        true);
}

MU_TEST(subghz_jarolift_128bit_test) {
    subghz_test_128bit_protocol_roundtrip(
        SUBGHZ_PROTOCOL_JAROLIFT_NAME,
        72,
        KEELOQ_LEARNING_NORMAL_JAROLIFT,
        0x0123456789ABCDEFULL,
        subghz_test_jarolift_create_wrapper,
        true,
        false);
}

MU_TEST_SUITE(subghz) {
    subghz_test_init();
    MU_RUN_TEST(subghz_keystore_test);
    MU_RUN_TEST(subghz_custom_btn_remap_test);

    MU_RUN_TEST(subghz_hal_async_tx_test);

    MU_RUN_TEST(subghz_decoder_came_atomo_test);
    MU_RUN_TEST(subghz_decoder_came_test);
    MU_RUN_TEST(subghz_decoder_came_twee_test);
    MU_RUN_TEST(subghz_decoder_faac_slh_test);
    MU_RUN_TEST(subghz_decoder_gate_tx_test);
    MU_RUN_TEST(subghz_decoder_hormann_hsm_test);
    MU_RUN_TEST(subghz_decoder_ido_test);
    MU_RUN_TEST(subghz_decoder_keeloq_test);
    MU_RUN_TEST(subghz_decoder_nero_radio_test);
    MU_RUN_TEST(subghz_decoder_nero_sketch_test);
    MU_RUN_TEST(subghz_decoder_nice_flo_test);
    MU_RUN_TEST(subghz_decoder_nice_flor_s_test);
    MU_RUN_TEST(subghz_decoder_princeton_test);
    MU_RUN_TEST(subghz_decoder_somfy_keytis_test);
    MU_RUN_TEST(subghz_decoder_somfy_telis_test);
    MU_RUN_TEST(subghz_decoder_linear_test);
    MU_RUN_TEST(subghz_decoder_linear_delta3_test);
    MU_RUN_TEST(subghz_decoder_megacode_test);
    MU_RUN_TEST(subghz_decoder_secplus_v1_test);
    MU_RUN_TEST(subghz_decoder_secplus_v2_test);
    MU_RUN_TEST(subghz_decoder_holtek_test);
    MU_RUN_TEST(subghz_decoder_power_smart_test);
    MU_RUN_TEST(subghz_decoder_marantec_test);
    MU_RUN_TEST(subghz_decoder_bett_test);
    MU_RUN_TEST(subghz_decoder_doitrand_test);
    MU_RUN_TEST(subghz_decoder_phoenix_v2_test);
    MU_RUN_TEST(subghz_decoder_honeywell_wdb_test);
    MU_RUN_TEST(subghz_decoder_magellan_test);
    MU_RUN_TEST(subghz_decoder_intertechno_v3_test);
    MU_RUN_TEST(subghz_decoder_clemsa_test);
    MU_RUN_TEST(subghz_decoder_ansonic_test);
    MU_RUN_TEST(subghz_decoder_smc5326_test);
    MU_RUN_TEST(subghz_decoder_holtek_ht12x_test);
    MU_RUN_TEST(subghz_decoder_dooya_test);
    MU_RUN_TEST(subghz_decoder_alutech_at_4n_test);
    MU_RUN_TEST(subghz_decoder_nice_one_test);
    MU_RUN_TEST(subghz_decoder_kinggates_stylo4k_test);
    MU_RUN_TEST(subghz_decoder_mastercode_test);
    MU_RUN_TEST(subghz_decoder_dickert_test);
    MU_RUN_TEST(subghz_decoder_roger_test);
    MU_RUN_TEST(subghz_decoder_hollarm_test);
    MU_RUN_TEST(subghz_decoder_reversrb2_test);
    MU_RUN_TEST(subghz_decoder_gangqi_test);
    MU_RUN_TEST(subghz_decoder_hay21_test);
    MU_RUN_TEST(subghz_decoder_feron_test);
    MU_RUN_TEST(subghz_decoder_legrand_test);
    MU_RUN_TEST(subghz_decoder_marantec24_test);
    // Weather station, TPMS, POCSAG, X10 and BiSecur decoders: subghz_plugins_decoders_test

    MU_RUN_TEST(subghz_encoder_princeton_test);
    MU_RUN_TEST(subghz_encoder_came_test);
    MU_RUN_TEST(subghz_encoder_came_twee_test);
    MU_RUN_TEST(subghz_encoder_gate_tx_test);
    MU_RUN_TEST(subghz_encoder_nice_flo_test);
    MU_RUN_TEST(subghz_encoder_keeloq_test);
    MU_RUN_TEST(subghz_encoder_linear_test);
    MU_RUN_TEST(subghz_encoder_linear_delta3_test);
    MU_RUN_TEST(subghz_encoder_megacode_test);
    MU_RUN_TEST(subghz_encoder_holtek_test);
    MU_RUN_TEST(subghz_encoder_secplus_v1_test);
    MU_RUN_TEST(subghz_encoder_secplus_v2_test);
    MU_RUN_TEST(subghz_encoder_power_smart_test);
    MU_RUN_TEST(subghz_encoder_marantec_test);
    MU_RUN_TEST(subghz_encoder_bett_test);
    MU_RUN_TEST(subghz_encoder_doitrand_test);
    MU_RUN_TEST(subghz_encoder_phoenix_v2_test);
    MU_RUN_TEST(subghz_encoder_honeywell_wdb_test);
    MU_RUN_TEST(subghz_encoder_magellan_test);
    MU_RUN_TEST(subghz_encoder_intertechno_v3_test);
    MU_RUN_TEST(subghz_encoder_clemsa_test);
    MU_RUN_TEST(subghz_encoder_ansonic_test);
    MU_RUN_TEST(subghz_encoder_smc5326_test);
    MU_RUN_TEST(subghz_encoder_holtek_ht12x_test);
    MU_RUN_TEST(subghz_encoder_dooya_test);
    MU_RUN_TEST(subghz_encoder_mastercode_test);
    MU_RUN_TEST(subghz_encoder_dickert_test);
    MU_RUN_TEST(subghz_encoder_feron_test);
    MU_RUN_TEST(subghz_encoder_roger_test);
    MU_RUN_TEST(subghz_encoder_gangqi_test);
    MU_RUN_TEST(subghz_encoder_marantec24_test);
    MU_RUN_TEST(subghz_encoder_hollarm_test);
    MU_RUN_TEST(subghz_encoder_reversrb2_test);
    MU_RUN_TEST(subghz_encoder_legrand_test);

    MU_RUN_TEST(subghz_receiver_row_display_test);
    MU_RUN_TEST(subghz_history_dedup_test);
    MU_RUN_TEST(subghz_history_dedup_benchmark_test);
    MU_RUN_TEST(subghz_kinggates_stylo_4k_128bit_test);
    MU_RUN_TEST(subghz_beninca_arc_128bit_test);
    MU_RUN_TEST(subghz_jarolift_128bit_test);
    MU_RUN_TEST(subghz_random_test);
    subghz_test_deinit();
    // Run after subghz_test_deinit so plugins are not loaded twice in RAM simultaneously
    MU_RUN_TEST(subghz_plugins_decoders_test);
}

int run_minunit_test_subghz(void) {
    MU_RUN_SUITE(subghz);
    return MU_EXIT_CODE;
}

TEST_API_DEFINE(run_minunit_test_subghz)
