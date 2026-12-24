#include <furi.h>
#include <furi_hal.h>
#include <storage/storage.h>

#include <nfc/nfc_device.h>
#include <nfc/helpers/nfc_data_generator.h>
#include <nfc/protocols/texkom/texkom.h>
#include <nfc/protocols/texkom/texkom_i.h>

#include <nfc/nfc_poller.h>
#include <nfc/nfc_listener.h>
#include <nfc/protocols/iso14443_3a/iso14443_3a.h>
#include <nfc/protocols/iso14443_3a/iso14443_3a_listener.h>
#include <nfc/protocols/iso14443_3a/iso14443_3a_poller.h>
#include <nfc/protocols/iso14443_3a/iso14443_3a_poller_sync.h>
#include <targets/f7/furi_hal/furi_hal_nfc_i.h>
#include <applications/main/nfc/helpers/nfc_trace.c>
#include <nfc/protocols/iso14443_4a/iso14443_4a.h>
#include <nfc/protocols/mf_desfire/mf_desfire.h>
#include <nfc/protocols/iso15693_3/iso15693_3.h>
#include <nfc/protocols/mf_ultralight/mf_ultralight.h>
#include <nfc/protocols/mf_ultralight/mf_ultralight_poller_sync.h>
#include <nfc/protocols/mf_classic/mf_classic_poller_sync.h>
#include <nfc/protocols/felica/felica.h>
#include <nfc/protocols/felica/felica_poller_sync.h>
#include <nfc/protocols/mf_classic/mf_classic_poller.h>
#include <nfc/protocols/mf_classic/mf_classic_poller_i.h>
#include <nfc/protocols/iso15693_3/iso15693_3_poller.h>
#include <nfc/protocols/slix/slix.h>
#include <nfc/protocols/slix/slix_i.h>
#include <nfc/protocols/slix/slix_poller.h>
#include <nfc/protocols/slix/slix_poller_i.h>

#include <nfc/nfc_poller.h>

#include <toolbox/keys_dict.h>
#include <nfc/nfc.h>

#include "../test.h" // IWYU pragma: keep

#define TAG "NfcTest"

#define NFC_TEST_NFC_DEV_PATH                         EXT_PATH("unit_tests/nfc/nfc_device_test.nfc")
#define NFC_APP_MF_CLASSIC_DICT_UNIT_TEST_PATH        EXT_PATH("unit_tests/mf_dict.nfc")
#define NFC_APP_MF_CLASSIC_NESTED_USER_DICT_TEST_PATH EXT_PATH("unit_tests/mf_nested_user.nfc")
#define NFC_APP_MF_CLASSIC_NESTED_SYS_DICT_TEST_PATH  EXT_PATH("unit_tests/mf_nested_sys.nfc")

#define NFC_TEST_FLAG_WORKER_DONE (1)

typedef enum {
    NfcTestMfClassicSendFrameTestStateAuth,
    NfcTestMfClassicSendFrameTestStateReadBlock,

    NfcTestMfClassicSendFrameTestStateFail,
    NfcTestMfClassicSendFrameTestStateSuccess,
} NfcTestMfClassicSendFrameTestState;

typedef struct {
    NfcTestMfClassicSendFrameTestState state;
    BitBuffer* tx_buf;
    BitBuffer* rx_buf;
    FuriThreadId thread_id;
} NfcTestMfClassicSendFrameTest;

typedef enum {
    NfcTestSlixPollerSetPasswordStateGetRandomNumber,
    NfcTestSlixPollerSetPasswordStateSetPassword,
} NfcTestSlixPollerSetPasswordState;

typedef struct {
    FuriThreadId thread_id;
    NfcTestSlixPollerSetPasswordState state;
    SlixRandomNumber random_number;
    SlixPassword password;
    SlixError error;
} NfcTestSlixPollerSetPasswordContext;

typedef struct {
    Storage* storage;
} NfcTest;

static NfcTest* nfc_test = NULL;

static void nfc_test_alloc(void) {
    nfc_test = malloc(sizeof(NfcTest));
    nfc_test->storage = furi_record_open(RECORD_STORAGE);
}

static void nfc_test_free(void) {
    furi_check(nfc_test);

    furi_record_close(RECORD_STORAGE);
    free(nfc_test);
    nfc_test = NULL;
}

static void nfc_test_save_and_load(NfcDevice* nfc_device_ref) {
    NfcDevice* nfc_device_dut = nfc_device_alloc();

    mu_assert(
        nfc_device_save(nfc_device_ref, NFC_TEST_NFC_DEV_PATH), "nfc_device_save() failed\r\n");

    mu_assert(
        nfc_device_load(nfc_device_dut, NFC_TEST_NFC_DEV_PATH), "nfc_device_load() failed\r\n");

    mu_assert(
        nfc_device_is_equal(nfc_device_ref, nfc_device_dut),
        "nfc_device_data_dut != nfc_device_data_ref\r\n");

    mu_assert(
        storage_simply_remove(nfc_test->storage, NFC_TEST_NFC_DEV_PATH),
        "storage_simply_remove() failed\r\n");

    nfc_device_free(nfc_device_dut);
}

static void iso14443_3a_file_test(uint8_t uid_len) {
    NfcDevice* nfc_device = nfc_device_alloc();

    Iso14443_3aData* data = iso14443_3a_alloc();
    data->uid_len = uid_len;
    furi_hal_random_fill_buf(data->uid, uid_len);
    furi_hal_random_fill_buf(data->atqa, sizeof(data->atqa));
    furi_hal_random_fill_buf(&data->sak, 1);

    nfc_device_set_data(nfc_device, NfcProtocolIso14443_3a, data);
    nfc_test_save_and_load(nfc_device);

    iso14443_3a_free(data);
    nfc_device_free(nfc_device);
}

static void nfc_file_test_with_generator(NfcDataGeneratorType type) {
    NfcDevice* nfc_device_ref = nfc_device_alloc();

    nfc_data_generator_fill_data(type, nfc_device_ref);
    nfc_test_save_and_load(nfc_device_ref);

    nfc_device_free(nfc_device_ref);
}

MU_TEST(iso14443_3a_4b_file_test) {
    iso14443_3a_file_test(4);
}

MU_TEST(iso14443_3a_7b_file_test) {
    iso14443_3a_file_test(7);
}

MU_TEST(mf_ultralight_file_test) {
    nfc_file_test_with_generator(NfcDataGeneratorTypeMfUltralight);
}

MU_TEST(mf_ultralight_ev1_11_file_test) {
    nfc_file_test_with_generator(NfcDataGeneratorTypeMfUltralightEV1_11);
}

MU_TEST(mf_ultralight_ev1_h11_file_test) {
    nfc_file_test_with_generator(NfcDataGeneratorTypeMfUltralightEV1_H11);
}

MU_TEST(mf_ultralight_ev1_21_file_test) {
    nfc_file_test_with_generator(NfcDataGeneratorTypeMfUltralightEV1_21);
}

MU_TEST(mf_ultralight_ev1_h21_file_test) {
    nfc_file_test_with_generator(NfcDataGeneratorTypeMfUltralightEV1_H21);
}

MU_TEST(mf_ultralight_ntag_203_file_test) {
    nfc_file_test_with_generator(NfcDataGeneratorTypeNTAG203);
}

MU_TEST(mf_ultralight_ntag_213_file_test) {
    nfc_file_test_with_generator(NfcDataGeneratorTypeNTAG213);
}

MU_TEST(mf_ultralight_ntag_215_file_test) {
    nfc_file_test_with_generator(NfcDataGeneratorTypeNTAG215);
}

MU_TEST(mf_ultralight_ntag_216_file_test) {
    nfc_file_test_with_generator(NfcDataGeneratorTypeNTAG216);
}

MU_TEST(mf_ultralight_ntag_i2c_1k_file_test) {
    nfc_file_test_with_generator(NfcDataGeneratorTypeNTAGI2C1k);
}

MU_TEST(mf_ultralight_ntag_i2c_2k_file_test) {
    nfc_file_test_with_generator(NfcDataGeneratorTypeNTAGI2C2k);
}

MU_TEST(mf_ultralight_ntag_i2c_plus_1k_file_test) {
    nfc_file_test_with_generator(NfcDataGeneratorTypeNTAGI2CPlus1k);
}

MU_TEST(mf_ultralight_ntag_i2c_plus_2k_file_test) {
    nfc_file_test_with_generator(NfcDataGeneratorTypeNTAGI2CPlus2k);
}

MU_TEST(mf_classic_mini_file_test) {
    nfc_file_test_with_generator(NfcDataGeneratorTypeMfClassicMini);
}

MU_TEST(mf_classic_1k_4b_file_test) {
    nfc_file_test_with_generator(NfcDataGeneratorTypeMfClassic1k_4b);
}

MU_TEST(mf_classic_1k_7b_file_test) {
    nfc_file_test_with_generator(NfcDataGeneratorTypeMfClassic1k_7b);
}

MU_TEST(mf_classic_4k_4b_file_test) {
    nfc_file_test_with_generator(NfcDataGeneratorTypeMfClassic4k_4b);
}

MU_TEST(mf_classic_4k_7b_file_test) {
    nfc_file_test_with_generator(NfcDataGeneratorTypeMfClassic4k_7b);
}

MU_TEST(iso14443_3a_reader) {
    Nfc* poller = nfc_alloc();
    Nfc* listener = nfc_alloc();

    Iso14443_3aData iso14443_3a_listener_data = {
        .uid_len = 7,
        .uid = {0x04, 0x51, 0x5C, 0xFA, 0x6F, 0x73, 0x81},
        .atqa = {0x44, 0x00},
        .sak = 0x00,
    };
    NfcListener* iso3_listener =
        nfc_listener_alloc(listener, NfcProtocolIso14443_3a, &iso14443_3a_listener_data);
    nfc_listener_start(iso3_listener, NULL, NULL);

    Iso14443_3aData iso14443_3a_poller_data = {};
    mu_assert(
        iso14443_3a_poller_sync_read(poller, &iso14443_3a_poller_data) == Iso14443_3aErrorNone,
        "iso14443_3a_poller_sync_read() failed");

    nfc_listener_stop(iso3_listener);
    mu_assert(
        iso14443_3a_is_equal(&iso14443_3a_poller_data, &iso14443_3a_listener_data),
        "Data not matches");

    nfc_listener_free(iso3_listener);
    nfc_free(listener);
    nfc_free(poller);
}

static void mf_ultralight_reader_test(const char* path) {
    FURI_LOG_I(TAG, "Testing file: %s", path);
    Nfc* poller = nfc_alloc();
    Nfc* listener = nfc_alloc();

    NfcDevice* nfc_device = nfc_device_alloc();
    mu_assert(nfc_device_load(nfc_device, path), "nfc_device_load() failed\r\n");

    MfUltralightData* data =
        (MfUltralightData*)nfc_device_get_data(nfc_device, NfcProtocolMfUltralight);

    uint32_t features = mf_ultralight_get_feature_support_set(data->type);
    bool pwd_supported =
        mf_ultralight_support_feature(features, MfUltralightFeatureSupportPasswordAuth);
    uint8_t pwd_num = mf_ultralight_get_pwd_page_num(data->type);
    const uint8_t zero_pwd[4] = {0, 0, 0, 0};

    if(pwd_supported && !memcmp(data->page[pwd_num].data, zero_pwd, sizeof(zero_pwd))) {
        data->pages_read -= 2;
    }

    NfcListener* mfu_listener = nfc_listener_alloc(listener, NfcProtocolMfUltralight, data);

    nfc_listener_start(mfu_listener, NULL, NULL);

    MfUltralightData* mfu_data = mf_ultralight_alloc();
    MfUltralightError error = mf_ultralight_poller_sync_read_card(poller, mfu_data, NULL);
    mu_assert(error == MfUltralightErrorNone, "mf_ultralight_poller_sync_read_card() failed");

    nfc_listener_stop(mfu_listener);
    nfc_listener_free(mfu_listener);

    MfUltralightData* mfu_other_data =
        (MfUltralightData*)nfc_device_get_data(nfc_device, NfcProtocolMfUltralight);
    mu_assert(mf_ultralight_is_equal(mfu_data, mfu_other_data), "Data mismatch");

    mf_ultralight_free(mfu_data);
    nfc_device_free(nfc_device);
    nfc_free(listener);
    nfc_free(poller);
}

MU_TEST(mf_ultralight_11_reader) {
    mf_ultralight_reader_test(EXT_PATH("unit_tests/nfc/Ultralight_11.nfc"));
}

MU_TEST(mf_ultralight_21_reader) {
    mf_ultralight_reader_test(EXT_PATH("unit_tests/nfc/Ultralight_21.nfc"));
}

MU_TEST(mf_ultralight_c_reader) {
    mf_ultralight_reader_test(EXT_PATH("unit_tests/nfc/Ultralight_C.nfc"));
}

MU_TEST(ntag_215_reader) {
    mf_ultralight_reader_test(EXT_PATH("unit_tests/nfc/Ntag215.nfc"));
}

MU_TEST(ntag_216_reader) {
    mf_ultralight_reader_test(EXT_PATH("unit_tests/nfc/Ntag216.nfc"));
}

MU_TEST(ntag_213_locked_reader) {
    FURI_LOG_I(TAG, "Testing Ntag215 locked file");
    Nfc* poller = nfc_alloc();
    Nfc* listener = nfc_alloc();

    NfcDeviceData* nfc_device = nfc_device_alloc();
    mu_assert(
        nfc_device_load(nfc_device, EXT_PATH("unit_tests/nfc/Ntag213_locked.nfc")),
        "nfc_device_load() failed\r\n");

    NfcListener* mfu_listener = nfc_listener_alloc(
        listener,
        NfcProtocolMfUltralight,
        nfc_device_get_data(nfc_device, NfcProtocolMfUltralight));
    nfc_listener_start(mfu_listener, NULL, NULL);

    MfUltralightData* mfu_data = mf_ultralight_alloc();
    MfUltralightError error = mf_ultralight_poller_sync_read_card(poller, mfu_data, NULL);
    mu_assert(error == MfUltralightErrorNone, "mf_ultralight_poller_sync_read_card() failed");

    nfc_listener_stop(mfu_listener);
    nfc_listener_free(mfu_listener);

    MfUltralightConfigPages* config = NULL;
    const MfUltralightData* mfu_ref_data =
        nfc_device_get_data(nfc_device, NfcProtocolMfUltralight);
    mu_assert(
        mf_ultralight_get_config_page(mfu_ref_data, &config),
        "mf_ultralight_get_config_page() failed");
    uint16_t pages_locked = config->auth0;

    mu_assert(mfu_data->pages_read == pages_locked, "Unexpected pages read");

    mf_ultralight_free(mfu_data);
    nfc_device_free(nfc_device);
    nfc_free(listener);
    nfc_free(poller);
}

static void mf_ultralight_write(void) {
    Nfc* poller = nfc_alloc();
    Nfc* listener = nfc_alloc();

    NfcDevice* nfc_device = nfc_device_alloc();
    nfc_data_generator_fill_data(NfcDataGeneratorTypeMfUltralightEV1_21, nfc_device);

    NfcListener* mfu_listener = nfc_listener_alloc(
        listener,
        NfcProtocolMfUltralight,
        nfc_device_get_data(nfc_device, NfcProtocolMfUltralight));
    nfc_listener_start(mfu_listener, NULL, NULL);

    MfUltralightData* mfu_data = mf_ultralight_alloc();

    // Initial read
    MfUltralightError error = mf_ultralight_poller_sync_read_card(poller, mfu_data, NULL);
    mu_assert(error == MfUltralightErrorNone, "mf_ultralight_poller_sync_read_card() failed");

    mu_assert(
        mf_ultralight_is_equal(mfu_data, nfc_device_get_data(nfc_device, NfcProtocolMfUltralight)),
        "Data not matches");

    // Write random data
    for(size_t i = 5; i < 15; i++) {
        MfUltralightPage page = {};
        FURI_LOG_D(TAG, "Writing page %d", i);
        furi_hal_random_fill_buf(page.data, sizeof(MfUltralightPage));
        mfu_data->page[i] = page;
        error = mf_ultralight_poller_sync_write_page(poller, i, &page);
        mu_assert(error == MfUltralightErrorNone, "mf_ultralight_poller_sync_write_page() failed");
    }

    // Verification read
    error = mf_ultralight_poller_sync_read_card(poller, mfu_data, NULL);
    mu_assert(error == MfUltralightErrorNone, "mf_ultralight_poller_sync_read_card() failed");

    nfc_listener_stop(mfu_listener);
    const MfUltralightData* mfu_listener_data =
        nfc_listener_get_data(mfu_listener, NfcProtocolMfUltralight);

    mu_assert(mf_ultralight_is_equal(mfu_data, mfu_listener_data), "Data not matches");

    nfc_listener_free(mfu_listener);
    mf_ultralight_free(mfu_data);
    nfc_device_free(nfc_device);
    nfc_free(listener);
    nfc_free(poller);
}

static void mf_classic_reader(void) {
    Nfc* poller = nfc_alloc();
    Nfc* listener = nfc_alloc();

    NfcDevice* nfc_device = nfc_device_alloc();
    nfc_data_generator_fill_data(NfcDataGeneratorTypeMfClassic4k_7b, nfc_device);
    NfcListener* mfc_listener = nfc_listener_alloc(
        listener, NfcProtocolMfClassic, nfc_device_get_data(nfc_device, NfcProtocolMfClassic));
    nfc_listener_start(mfc_listener, NULL, NULL);

    MfClassicBlock block = {};
    MfClassicKey key = {.data = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff}};

    mf_classic_poller_sync_read_block(poller, 0, &key, MfClassicKeyTypeA, &block);

    nfc_listener_stop(mfc_listener);
    nfc_listener_free(mfc_listener);

    const MfClassicData* mfc_data = nfc_device_get_data(nfc_device, NfcProtocolMfClassic);
    mu_assert(memcmp(&mfc_data->block[0], &block, sizeof(MfClassicBlock)) == 0, "Data mismatch");

    nfc_device_free(nfc_device);
    nfc_free(listener);
    nfc_free(poller);
}

static void mf_classic_write(void) {
    Nfc* poller = nfc_alloc();
    Nfc* listener = nfc_alloc();

    NfcDevice* nfc_device = nfc_device_alloc();
    nfc_data_generator_fill_data(NfcDataGeneratorTypeMfClassic4k_7b, nfc_device);
    NfcListener* mfc_listener = nfc_listener_alloc(
        listener, NfcProtocolMfClassic, nfc_device_get_data(nfc_device, NfcProtocolMfClassic));
    nfc_listener_start(mfc_listener, NULL, NULL);

    MfClassicBlock block_write = {};
    MfClassicBlock block_read = {};
    furi_hal_random_fill_buf(block_write.data, sizeof(MfClassicBlock));
    MfClassicKey key = {.data = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff}};

    mf_classic_poller_sync_write_block(poller, 1, &key, MfClassicKeyTypeA, &block_write);
    mf_classic_poller_sync_read_block(poller, 1, &key, MfClassicKeyTypeA, &block_read);

    nfc_listener_stop(mfc_listener);
    nfc_listener_free(mfc_listener);

    mu_assert(memcmp(&block_read, &block_write, sizeof(MfClassicBlock)) == 0, "Data mismatch");

    nfc_device_free(nfc_device);
    nfc_free(listener);
    nfc_free(poller);
}

static void mf_classic_value_block(void) {
    Nfc* poller = nfc_alloc();
    Nfc* listener = nfc_alloc();

    NfcDevice* nfc_device = nfc_device_alloc();
    nfc_data_generator_fill_data(NfcDataGeneratorTypeMfClassic4k_7b, nfc_device);
    NfcListener* mfc_listener = nfc_listener_alloc(
        listener, NfcProtocolMfClassic, nfc_device_get_data(nfc_device, NfcProtocolMfClassic));
    nfc_listener_start(mfc_listener, NULL, NULL);

    MfClassicKey key = {.data = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff}};

    int32_t value = 228;
    MfClassicBlock block_write = {};
    mf_classic_value_to_block(value, 1, &block_write);

    MfClassicError error = MfClassicErrorNone;
    error = mf_classic_poller_sync_write_block(poller, 1, &key, MfClassicKeyTypeA, &block_write);
    mu_assert(error == MfClassicErrorNone, "Write failed");

    int32_t data = 200;
    int32_t new_value = 0;
    error =
        mf_classic_poller_sync_change_value(poller, 1, &key, MfClassicKeyTypeA, data, &new_value);
    mu_assert(error == MfClassicErrorNone, "Value increment failed");
    mu_assert(new_value == value + data, "Value not match");

    error =
        mf_classic_poller_sync_change_value(poller, 1, &key, MfClassicKeyTypeA, -data, &new_value);
    mu_assert(error == MfClassicErrorNone, "Value decrement failed");
    mu_assert(new_value == value, "Value not match");

    nfc_listener_stop(mfc_listener);
    nfc_listener_free(mfc_listener);
    nfc_device_free(nfc_device);
    nfc_free(listener);
    nfc_free(poller);
}

NfcCommand mf_classic_poller_send_frame_callback(NfcGenericEventEx event, void* context) {
    furi_check(event.poller);
    furi_check(event.parent_event_data);
    furi_check(context);

    NfcCommand command = NfcCommandContinue;
    MfClassicPoller* instance = event.poller;
    NfcTestMfClassicSendFrameTest* frame_test = context;
    Iso14443_3aPollerEvent* iso3_event = event.parent_event_data;

    MfClassicError error = MfClassicErrorNone;
    if(iso3_event->type == Iso14443_3aPollerEventTypeReady) {
        if(frame_test->state == NfcTestMfClassicSendFrameTestStateAuth) {
            MfClassicKey key = {
                .data = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff},
            };
            error = mf_classic_poller_auth(instance, 0, &key, MfClassicKeyTypeA, NULL, false);
            frame_test->state = (error == MfClassicErrorNone) ?
                                    NfcTestMfClassicSendFrameTestStateReadBlock :
                                    NfcTestMfClassicSendFrameTestStateFail;
        } else if(frame_test->state == NfcTestMfClassicSendFrameTestStateReadBlock) {
            do {
                const uint8_t read_block_cmd[] = {
                    0x30,
                    0x01,
                    0x8b,
                    0xb9,
                };
                bit_buffer_copy_bytes(frame_test->tx_buf, read_block_cmd, sizeof(read_block_cmd));

                error = mf_classic_poller_send_encrypted_frame(
                    instance, frame_test->tx_buf, frame_test->rx_buf, 200000);
                if(error != MfClassicErrorNone) break;
                if(bit_buffer_get_size_bytes(frame_test->rx_buf) != 18) {
                    error = MfClassicErrorProtocol;
                    break;
                }

                const uint8_t* rx_data = bit_buffer_get_data(frame_test->rx_buf);
                const uint8_t rx_data_ref[16] = {0};
                if(memcmp(rx_data, rx_data_ref, sizeof(rx_data_ref)) != 0) {
                    error = MfClassicErrorProtocol;
                    break;
                }
            } while(false);

            frame_test->state = (error == MfClassicErrorNone) ?
                                    NfcTestMfClassicSendFrameTestStateSuccess :
                                    NfcTestMfClassicSendFrameTestStateFail;
        } else if(frame_test->state == NfcTestMfClassicSendFrameTestStateSuccess) {
            command = NfcCommandStop;
        } else if(frame_test->state == NfcTestMfClassicSendFrameTestStateFail) {
            command = NfcCommandStop;
        }
    } else {
        frame_test->state = NfcTestMfClassicSendFrameTestStateFail;
        command = NfcCommandStop;
    }

    if(command == NfcCommandStop) {
        furi_thread_flags_set(frame_test->thread_id, NFC_TEST_FLAG_WORKER_DONE);
    }

    return command;
}

MU_TEST(mf_classic_send_frame_test) {
    Nfc* poller = nfc_alloc();
    Nfc* listener = nfc_alloc();

    NfcDevice* nfc_device = nfc_device_alloc();
    nfc_data_generator_fill_data(NfcDataGeneratorTypeMfClassic4k_7b, nfc_device);
    NfcListener* mfc_listener = nfc_listener_alloc(
        listener, NfcProtocolMfClassic, nfc_device_get_data(nfc_device, NfcProtocolMfClassic));
    nfc_listener_start(mfc_listener, NULL, NULL);

    NfcPoller* mfc_poller = nfc_poller_alloc(poller, NfcProtocolMfClassic);
    NfcTestMfClassicSendFrameTest context = {
        .state = NfcTestMfClassicSendFrameTestStateAuth,
        .thread_id = furi_thread_get_current_id(),
        .tx_buf = bit_buffer_alloc(32),
        .rx_buf = bit_buffer_alloc(32),
    };
    nfc_poller_start_ex(mfc_poller, mf_classic_poller_send_frame_callback, &context);

    uint32_t flag =
        furi_thread_flags_wait(NFC_TEST_FLAG_WORKER_DONE, FuriFlagWaitAny, FuriWaitForever);
    mu_assert(flag == NFC_TEST_FLAG_WORKER_DONE, "Wrong thread flag");
    nfc_poller_stop(mfc_poller);
    nfc_poller_free(mfc_poller);

    mu_assert(
        context.state == NfcTestMfClassicSendFrameTestStateSuccess, "Wrong test state at the end");

    bit_buffer_free(context.tx_buf);
    bit_buffer_free(context.rx_buf);
    nfc_listener_stop(mfc_listener);
    nfc_listener_free(mfc_listener);
    nfc_device_free(nfc_device);
    nfc_free(listener);
    nfc_free(poller);
}

MU_TEST(mf_classic_dict_test) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    if(storage_common_stat(storage, NFC_APP_MF_CLASSIC_DICT_UNIT_TEST_PATH, NULL) == FSE_OK) {
        mu_assert(
            storage_simply_remove(storage, NFC_APP_MF_CLASSIC_DICT_UNIT_TEST_PATH),
            "Remove test dict failed");
    }

    KeysDict* dict = keys_dict_alloc(
        NFC_APP_MF_CLASSIC_DICT_UNIT_TEST_PATH, KeysDictModeOpenAlways, sizeof(MfClassicKey));
    mu_assert(dict != NULL, "keys_dict_alloc() failed");

    size_t dict_keys_total = keys_dict_get_total_keys(dict);
    mu_assert(dict_keys_total == 0, "keys_dict_keys_total() failed");

    const uint32_t test_key_num = 30;
    MfClassicKey* key_arr_ref = malloc(test_key_num * sizeof(MfClassicKey));
    for(size_t i = 0; i < test_key_num; i++) {
        furi_hal_random_fill_buf(key_arr_ref[i].data, sizeof(MfClassicKey));
        mu_assert(
            keys_dict_add_key(dict, key_arr_ref[i].data, sizeof(MfClassicKey)), "add key failed");

        size_t dict_keys_total = keys_dict_get_total_keys(dict);
        mu_assert(dict_keys_total == (i + 1), "keys_dict_keys_total() failed");
    }

    keys_dict_free(dict);

    dict = keys_dict_alloc(
        NFC_APP_MF_CLASSIC_DICT_UNIT_TEST_PATH, KeysDictModeOpenAlways, sizeof(MfClassicKey));
    mu_assert(dict != NULL, "keys_dict_alloc() failed");

    dict_keys_total = keys_dict_get_total_keys(dict);
    mu_assert(dict_keys_total == test_key_num, "keys_dict_keys_total() failed");

    MfClassicKey key_dut = {};
    size_t key_idx = 0;
    while(keys_dict_get_next_key(dict, key_dut.data, sizeof(MfClassicKey))) {
        mu_assert(
            memcmp(key_arr_ref[key_idx].data, key_dut.data, sizeof(MfClassicKey)) == 0,
            "Loaded key data mismatch");
        key_idx++;
    }

    uint32_t delete_keys_idx[] = {1, 3, 9, 11, 19, 27};

    for(size_t i = 0; i < COUNT_OF(delete_keys_idx); i++) {
        MfClassicKey* key = &key_arr_ref[delete_keys_idx[i]];
        mu_assert(
            keys_dict_is_key_present(dict, key->data, sizeof(MfClassicKey)),
            "keys_dict_is_key_present() failed");
        mu_assert(
            keys_dict_delete_key(dict, key->data, sizeof(MfClassicKey)),
            "keys_dict_delete_key() failed");
    }

    dict_keys_total = keys_dict_get_total_keys(dict);
    mu_assert(
        dict_keys_total == test_key_num - COUNT_OF(delete_keys_idx),
        "keys_dict_keys_total() failed");

    keys_dict_free(dict);
    free(key_arr_ref);

    mu_assert(
        storage_simply_remove(storage, NFC_APP_MF_CLASSIC_DICT_UNIT_TEST_PATH),
        "Remove test dict failed");
}

static bool nfc_test_write_raw_file(Storage* storage, const char* path, const char* content) {
    File* file = storage_file_alloc(storage);
    size_t len = strlen(content);
    bool ok = storage_file_open(file, path, FSAM_WRITE, FSOM_CREATE_ALWAYS) &&
              (storage_file_write(file, content, len) == len);
    storage_file_close(file);
    storage_file_free(file);
    return ok;
}

static bool nfc_test_verify_raw_file(Storage* storage, const char* path, const char* expected) {
    File* file = storage_file_alloc(storage);
    size_t expected_len = strlen(expected);
    bool ok = false;
    if(storage_file_open(file, path, FSAM_READ, FSOM_OPEN_EXISTING)) {
        uint64_t actual_size = storage_file_size(file);
        if(actual_size == expected_len) {
            char* buf = malloc(expected_len + 1);
            if(buf) {
                size_t bytes_read = storage_file_read(file, buf, expected_len);
                ok = (bytes_read == expected_len) && (memcmp(buf, expected, expected_len) == 0);
                free(buf);
            }
        }
    }
    storage_file_close(file);
    storage_file_free(file);
    return ok;
}

MU_TEST(mf_classic_dict_readonly_test) {
    Storage* storage = nfc_test->storage;
    const MfClassicKey expected_keys[] = {
        {{0xA0, 0xA1, 0xA2, 0xA3, 0xA4, 0xA5}},
        {{0xB0, 0xB1, 0xB2, 0xB3, 0xB4, 0xB5}},
        {{0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}},
    };
    const char* cases[] = {
        "# With trailing newline\nA0A1A2A3A4A5\nB0B1B2B3B4B5\nFFFFFFFFFFFF\n",
        "# Without trailing newline\nA0A1A2A3A4A5\nB0B1B2B3B4B5\nFFFFFFFFFFFF",
    };

    for(size_t c = 0; c < COUNT_OF(cases); c++) {
        mu_assert(
            nfc_test_write_raw_file(storage, NFC_APP_MF_CLASSIC_DICT_UNIT_TEST_PATH, cases[c]),
            "Write test dict failed");

        KeysDict* dict = keys_dict_alloc(
            NFC_APP_MF_CLASSIC_DICT_UNIT_TEST_PATH,
            KeysDictModeOpenExistingReadOnly,
            sizeof(MfClassicKey));
        mu_assert(dict != NULL, "keys_dict_alloc(ReadOnly) failed");
        mu_assert(keys_dict_get_total_keys(dict) == 0, "ReadOnly mode should skip line counting");

        MfClassicKey key_dut = {};
        size_t key_idx = 0;
        while(keys_dict_get_next_key(dict, key_dut.data, sizeof(MfClassicKey))) {
            mu_assert(key_idx < COUNT_OF(expected_keys), "Unexpected extra key read");
            mu_assert(
                memcmp(expected_keys[key_idx].data, key_dut.data, sizeof(MfClassicKey)) == 0,
                "ReadOnly key data mismatch");
            key_idx++;
        }
        mu_assert(key_idx == COUNT_OF(expected_keys), "ReadOnly key count mismatch");

        mu_assert(keys_dict_rewind(dict), "ReadOnly rewind failed");
        key_idx = 0;
        while(keys_dict_get_next_key(dict, key_dut.data, sizeof(MfClassicKey))) {
            mu_assert(key_idx < COUNT_OF(expected_keys), "Unexpected extra key after rewind");
            mu_assert(
                memcmp(expected_keys[key_idx].data, key_dut.data, sizeof(MfClassicKey)) == 0,
                "ReadOnly key after rewind mismatch");
            key_idx++;
        }
        mu_assert(key_idx == COUNT_OF(expected_keys), "ReadOnly key count after rewind mismatch");

        keys_dict_free(dict);

        mu_assert(
            nfc_test_verify_raw_file(storage, NFC_APP_MF_CLASSIC_DICT_UNIT_TEST_PATH, cases[c]),
            "ReadOnly mode modified dictionary file");
    }

    mu_assert(
        storage_simply_remove(storage, NFC_APP_MF_CLASSIC_DICT_UNIT_TEST_PATH),
        "Remove test dict failed");
}

static bool nfc_test_key_matches_nonce(
    const MfClassicKey* key,
    const MfClassicNestedNonce* nonce,
    bool is_weak) {
    uint32_t nt_enc_plain = crypto1_decrypt_nt_enc(nonce->cuid, nonce->nt_enc, *key);
    if(is_weak && !crypto1_is_weak_prng_nonce(nt_enc_plain)) {
        return false;
    }
    return crypto1_nonce_matches_encrypted_parity_bits(
        nt_enc_plain, nt_enc_plain ^ nonce->nt_enc, nonce->par);
}

static void nfc_test_make_key(uint64_t val, MfClassicKey* out) {
    bit_lib_num_to_bytes_be(val, sizeof(MfClassicKey), out->data);
}

static KeysDict* nfc_test_create_dict_with_keys(
    Storage* storage,
    const char* path,
    const MfClassicKey* keys,
    size_t count) {
    if(storage_common_stat(storage, path, NULL) == FSE_OK) {
        storage_simply_remove(storage, path);
    }

    KeysDict* dict = keys_dict_alloc(path, KeysDictModeOpenAlways, sizeof(MfClassicKey));
    if(!dict) return NULL;

    for(size_t i = 0; i < count; i++) {
        if(!keys_dict_add_key(dict, keys[i].data, sizeof(MfClassicKey))) {
            keys_dict_free(dict);
            return NULL;
        }
    }

    return dict;
}

MU_TEST(mf_classic_nested_dict_resume_test) {
    Storage* storage = nfc_test->storage;

    // Deterministic non-weak nonce (~1/8 of keys match parity bits)
    MfClassicNestedNonce nonce = {
        .cuid = 0x12345678,
        .nt_enc = 0x87654321,
        .par = 0x0E,
    };
    MfClassicNestedNonceArray nonce_array = {
        .nonces = &nonce,
        .count = 1,
    };

    // Collect deterministic matching and non-matching keys
    MfClassicKey matching[6];
    MfClassicKey non_matching[6];
    size_t match_cnt = 0;
    size_t non_match_cnt = 0;
    for(uint64_t v = 0xA00000000001ULL;
        (match_cnt < COUNT_OF(matching)) || (non_match_cnt < COUNT_OF(non_matching));
        v++) {
        MfClassicKey candidate;
        nfc_test_make_key(v, &candidate);
        if(nfc_test_key_matches_nonce(&candidate, &nonce, false)) {
            if(match_cnt < COUNT_OF(matching)) matching[match_cnt++] = candidate;
        } else {
            if(non_match_cnt < COUNT_OF(non_matching)) non_matching[non_match_cnt++] = candidate;
        }
    }

    // 1. Fresh search, multi-resume across user_dict and system_dict, EOF transition
    const MfClassicKey user_keys[] = {
        non_matching[0],
        matching[0],
        non_matching[1],
        matching[1], // Last key in user_dict to test EOF transition
    };
    const MfClassicKey sys_keys[] = {
        matching[2],
        non_matching[2],
        matching[3],
        non_matching[3],
    };

    KeysDict* user_dict = nfc_test_create_dict_with_keys(
        storage, NFC_APP_MF_CLASSIC_NESTED_USER_DICT_TEST_PATH, user_keys, COUNT_OF(user_keys));
    KeysDict* sys_dict = nfc_test_create_dict_with_keys(
        storage, NFC_APP_MF_CLASSIC_NESTED_SYS_DICT_TEST_PATH, sys_keys, COUNT_OF(sys_keys));
    mu_assert(user_dict != NULL, "user_dict alloc failed");
    mu_assert(sys_dict != NULL, "sys_dict alloc failed");

    MfClassicPollerDictAttackContext ctx = {};
    ctx.nested_phase = MfClassicNestedPhaseDictAttack;

    // Fresh search -> matching[0] in user_dict
    MfClassicKey* found = mf_classic_poller_search_dicts_for_nonce_key(
        &ctx, &nonce_array, sys_dict, user_dict, false);
    mu_assert(found != NULL, "Expected matching[0]");
    mu_assert(memcmp(found->data, matching[0].data, sizeof(MfClassicKey)) == 0, "Wrong key #0");
    mu_assert(ctx.nested_dict_index == 0, "Expected user_dict index");
    ctx.current_key = *found;
    free(found);

    // Resume within user_dict -> matching[1] (last key in user_dict)
    ctx.nested_phase = MfClassicNestedPhaseDictAttackResume;
    found = mf_classic_poller_search_dicts_for_nonce_key(
        &ctx, &nonce_array, sys_dict, user_dict, false);
    mu_assert(found != NULL, "Expected matching[1]");
    mu_assert(memcmp(found->data, matching[1].data, sizeof(MfClassicKey)) == 0, "Wrong key #1");
    mu_assert(ctx.nested_dict_index == 0, "Expected user_dict index");
    ctx.current_key = *found;
    free(found);

    // Resume across user_dict EOF -> matching[2] at byte 0 of system_dict
    found = mf_classic_poller_search_dicts_for_nonce_key(
        &ctx, &nonce_array, sys_dict, user_dict, false);
    mu_assert(found != NULL, "Expected matching[2]");
    mu_assert(memcmp(found->data, matching[2].data, sizeof(MfClassicKey)) == 0, "Wrong key #2");
    mu_assert(ctx.nested_dict_index == 1, "Expected system_dict index");
    ctx.current_key = *found;
    free(found);

    // Resume within system_dict -> matching[3]
    found = mf_classic_poller_search_dicts_for_nonce_key(
        &ctx, &nonce_array, sys_dict, user_dict, false);
    mu_assert(found != NULL, "Expected matching[3]");
    mu_assert(memcmp(found->data, matching[3].data, sizeof(MfClassicKey)) == 0, "Wrong key #3");
    mu_assert(ctx.nested_dict_index == 1, "Expected system_dict index");
    ctx.current_key = *found;
    free(found);

    // Resume past system_dict EOF -> NULL
    found = mf_classic_poller_search_dicts_for_nonce_key(
        &ctx, &nonce_array, sys_dict, user_dict, false);
    mu_assert(found == NULL, "Expected NULL at EOF");

    // 2. Fresh search after exhaustion rewinds both dictionaries
    ctx.nested_phase = MfClassicNestedPhaseDictAttack;
    found = mf_classic_poller_search_dicts_for_nonce_key(
        &ctx, &nonce_array, sys_dict, user_dict, false);
    mu_assert(found != NULL, "Expected rewind to matching[0]");
    mu_assert(
        memcmp(found->data, matching[0].data, sizeof(MfClassicKey)) == 0,
        "Fresh search did not rewind user_dict");
    mu_assert(ctx.nested_dict_index == 0, "Expected user_dict index after rewind");
    free(found);

    // 3. Missing user_dict (NULL)
    ctx.nested_phase = MfClassicNestedPhaseDictAttack;
    found =
        mf_classic_poller_search_dicts_for_nonce_key(&ctx, &nonce_array, sys_dict, NULL, false);
    mu_assert(found != NULL, "Expected matching[2] with NULL user_dict");
    mu_assert(
        memcmp(found->data, matching[2].data, sizeof(MfClassicKey)) == 0, "Wrong sys key #0");
    mu_assert(ctx.nested_dict_index == 1, "Expected system_dict index");
    free(found);

    ctx.nested_phase = MfClassicNestedPhaseDictAttackResume;
    found =
        mf_classic_poller_search_dicts_for_nonce_key(&ctx, &nonce_array, sys_dict, NULL, false);
    mu_assert(found != NULL, "Expected matching[3] on resume with NULL user_dict");
    mu_assert(
        memcmp(found->data, matching[3].data, sizeof(MfClassicKey)) == 0, "Wrong sys key #1");
    free(found);

    found =
        mf_classic_poller_search_dicts_for_nonce_key(&ctx, &nonce_array, sys_dict, NULL, false);
    mu_assert(found == NULL, "Expected NULL after system_dict EOF");

    keys_dict_free(user_dict);
    keys_dict_free(sys_dict);

    // 4. Duplicate keys across both dictionaries must advance strictly forward without looping
    const MfClassicKey dup_user_keys[] = {matching[0], matching[0]};
    const MfClassicKey dup_sys_keys[] = {matching[0], matching[1]};

    user_dict = nfc_test_create_dict_with_keys(
        storage,
        NFC_APP_MF_CLASSIC_NESTED_USER_DICT_TEST_PATH,
        dup_user_keys,
        COUNT_OF(dup_user_keys));
    sys_dict = nfc_test_create_dict_with_keys(
        storage,
        NFC_APP_MF_CLASSIC_NESTED_SYS_DICT_TEST_PATH,
        dup_sys_keys,
        COUNT_OF(dup_sys_keys));
    mu_assert(user_dict != NULL, "dup user_dict alloc failed");
    mu_assert(sys_dict != NULL, "dup sys_dict alloc failed");

    const MfClassicKey* dup_expected[] = {&matching[0], &matching[0], &matching[0], &matching[1]};
    ctx.nested_phase = MfClassicNestedPhaseDictAttack;
    for(size_t i = 0; i < COUNT_OF(dup_expected); i++) {
        found = mf_classic_poller_search_dicts_for_nonce_key(
            &ctx, &nonce_array, sys_dict, user_dict, false);
        mu_assert(found != NULL, "Expected duplicate candidate");
        mu_assert(
            memcmp(found->data, dup_expected[i]->data, sizeof(MfClassicKey)) == 0,
            "Duplicate progression mismatch");
        ctx.current_key = *found;
        free(found);
        ctx.nested_phase = MfClassicNestedPhaseDictAttackResume;
    }
    found = mf_classic_poller_search_dicts_for_nonce_key(
        &ctx, &nonce_array, sys_dict, user_dict, false);
    mu_assert(found == NULL, "Duplicate keys caused infinite resume loop");

    keys_dict_free(user_dict);
    keys_dict_free(sys_dict);

    // 5. Repeated-resume benchmark on a fixed dictionary (strictly forward, no revisited keys)
    const size_t bench_key_count = 128;
    MfClassicKey* bench_keys = malloc(bench_key_count * sizeof(MfClassicKey));
    mu_assert(bench_keys != NULL, "bench_keys alloc failed");

    size_t expected_matches = 0;
    for(size_t i = 0; i < bench_key_count; i++) {
        nfc_test_make_key(0xB00000000001ULL + i, &bench_keys[i]);
        if(nfc_test_key_matches_nonce(&bench_keys[i], &nonce, false)) {
            expected_matches++;
        }
    }
    mu_assert(expected_matches > 1, "Expected multiple matching keys in benchmark dict");

    sys_dict = nfc_test_create_dict_with_keys(
        storage, NFC_APP_MF_CLASSIC_NESTED_SYS_DICT_TEST_PATH, bench_keys, bench_key_count);
    mu_assert(sys_dict != NULL, "bench sys_dict alloc failed");

    uint32_t start_tick = furi_get_tick();
    size_t observed_matches = 0;
    uint64_t prev_key_val = 0;
    ctx.nested_phase = MfClassicNestedPhaseDictAttack;
    while((found = mf_classic_poller_search_dicts_for_nonce_key(
               &ctx, &nonce_array, sys_dict, NULL, false)) != NULL) {
        uint64_t cur_key_val = bit_lib_bytes_to_num_be(found->data, sizeof(MfClassicKey));
        mu_assert(cur_key_val > prev_key_val, "Resumed search revisited a prior key");
        prev_key_val = cur_key_val;
        ctx.current_key = *found;
        free(found);
        observed_matches++;
        ctx.nested_phase = MfClassicNestedPhaseDictAttackResume;
    }
    uint32_t elapsed_ticks = furi_get_tick() - start_tick;

    mu_assert(
        observed_matches == expected_matches,
        "Observed match count did not equal expected matches");
    FURI_LOG_I(
        TAG,
        "Nested dict resume bench: %zu keys, %zu resumes in %lu ticks",
        bench_key_count,
        observed_matches,
        elapsed_ticks);

    keys_dict_free(sys_dict);
    free(bench_keys);

    // 6. Multi-target single-pass batch scan: ascending target order, false-positive resume,
    //    and key-reuse pruning across user_dict and system_dict
    const uint32_t batch_cuid = 0x12345678;
    const MfClassicNestedNonce batch_nonce_a = {
        .cuid = batch_cuid,
        .nt_enc = 0x87654321,
        .par = 0x0E,
    };
    const MfClassicNestedNonce batch_nonce_b = {
        .cuid = batch_cuid,
        .nt_enc = 0x13579BDF,
        .par = 0x05,
    };

    MfClassicKey batch_key_a[2] = {};
    MfClassicKey batch_key_b = {};
    MfClassicKey batch_filler[2] = {};
    size_t found_a_cnt = 0;
    bool found_b = false;
    size_t filler_cnt = 0;
    for(uint64_t v = 0xC00000000001ULL; found_a_cnt < 2 || !found_b || filler_cnt < 2; v++) {
        MfClassicKey k = {};
        nfc_test_make_key(v, &k);
        bool ma = nfc_test_key_matches_nonce(&k, &batch_nonce_a, false);
        bool mb = nfc_test_key_matches_nonce(&k, &batch_nonce_b, false);
        if(ma && !mb && found_a_cnt < 2) {
            batch_key_a[found_a_cnt++] = k;
        } else if(mb && !ma && !found_b) {
            batch_key_b = k;
            found_b = true;
        } else if(!ma && !mb && filler_cnt < 2) {
            batch_filler[filler_cnt++] = k;
        }
    }

    const MfClassicKey batch_user_keys[] = {batch_filler[0], batch_key_a[0], batch_key_a[1]};
    const MfClassicKey batch_sys_keys[] = {batch_filler[1], batch_key_b};
    user_dict = nfc_test_create_dict_with_keys(
        storage,
        NFC_APP_MF_CLASSIC_NESTED_USER_DICT_TEST_PATH,
        batch_user_keys,
        COUNT_OF(batch_user_keys));
    sys_dict = nfc_test_create_dict_with_keys(
        storage,
        NFC_APP_MF_CLASSIC_NESTED_SYS_DICT_TEST_PATH,
        batch_sys_keys,
        COUNT_OF(batch_sys_keys));
    mu_assert(user_dict != NULL, "batch user_dict alloc failed");
    mu_assert(sys_dict != NULL, "batch sys_dict alloc failed");

    MfClassicNestedDictBatch batch = {};
    mu_assert(
        mf_classic_nested_dict_batch_init(&batch, batch_cuid, 8, false), "batch init failed");
    mu_assert(
        mf_classic_nested_dict_batch_add_nonce(
            &batch, 1, MfClassicKeyTypeA, batch_nonce_a.nt_enc, batch_nonce_a.par),
        "batch add target 0 failed");
    mu_assert(
        mf_classic_nested_dict_batch_add_nonce(
            &batch, 3, MfClassicKeyTypeB, batch_nonce_b.nt_enc, batch_nonce_b.par),
        "batch add target 1 failed");
    mu_assert(
        mf_classic_nested_dict_batch_add_nonce(
            &batch, 5, MfClassicKeyTypeA, batch_nonce_a.nt_enc, batch_nonce_a.par),
        "batch add target 2 failed");

    MfClassicKey batch_out_key = {};
    size_t batch_matched_idx = 99;
    ctx.nested_phase = MfClassicNestedPhaseDictAttack;

    // First match (treated as false positive) -> lowest matching target (idx 0: sector 1 KeyA)
    mu_assert(
        mf_classic_poller_search_dicts_for_nonce_batch(
            &ctx, &batch, sys_dict, user_dict, false, &batch_out_key, &batch_matched_idx),
        "Expected batch_key_a[0]");
    mu_assert(
        memcmp(batch_out_key.data, batch_key_a[0].data, sizeof(MfClassicKey)) == 0,
        "Wrong batch key #0");
    mu_assert(batch_matched_idx == 0, "Expected lowest matching target idx 0");

    // Resume after false positive -> advances to batch_key_a[1] without rewinding
    ctx.nested_phase = MfClassicNestedPhaseDictAttackResume;
    mu_assert(
        mf_classic_poller_search_dicts_for_nonce_batch(
            &ctx, &batch, sys_dict, user_dict, false, &batch_out_key, &batch_matched_idx),
        "Expected batch_key_a[1]");
    mu_assert(
        memcmp(batch_out_key.data, batch_key_a[1].data, sizeof(MfClassicKey)) == 0,
        "Wrong batch key #1");
    mu_assert(batch_matched_idx == 0, "Expected lowest matching target idx 0 on resume");

    // Simulate key-reuse resolving both idx 0 and idx 2
    batch.targets[0].resolved = true;
    batch.targets[2].resolved = true;

    // Resume crosses user_dict EOF into system_dict -> matches idx 1 (sector 3 KeyB)
    mu_assert(
        mf_classic_poller_search_dicts_for_nonce_batch(
            &ctx, &batch, sys_dict, user_dict, false, &batch_out_key, &batch_matched_idx),
        "Expected batch_key_b");
    mu_assert(
        memcmp(batch_out_key.data, batch_key_b.data, sizeof(MfClassicKey)) == 0,
        "Wrong batch key #2");
    mu_assert(batch_matched_idx == 1, "Expected target idx 1");

    // All targets resolved -> immediate false return
    batch.targets[1].resolved = true;
    mu_assert(
        !mf_classic_poller_search_dicts_for_nonce_batch(
            &ctx, &batch, sys_dict, user_dict, false, &batch_out_key, &batch_matched_idx),
        "Expected false once all targets resolved");

    mf_classic_nested_dict_batch_free(&batch);
    keys_dict_free(user_dict);
    keys_dict_free(sys_dict);

    storage_simply_remove(storage, NFC_APP_MF_CLASSIC_NESTED_USER_DICT_TEST_PATH);
    storage_simply_remove(storage, NFC_APP_MF_CLASSIC_NESTED_SYS_DICT_TEST_PATH);
}

static FelicaError
    felica_do_request_response(FelicaData* felica_data, const FelicaCardKey* card_key) {
    NfcDeviceData* nfc_device = nfc_device_alloc();

    FelicaError error = FelicaErrorNone;
    if(!nfc_device_load(nfc_device, EXT_PATH("unit_tests/nfc/Felica.nfc"))) {
        error = FelicaErrorNotPresent;
    } else {
        Nfc* poller = nfc_alloc();
        Nfc* listener = nfc_alloc();
        NfcListener* felica_listener = nfc_listener_alloc(
            listener, NfcProtocolFelica, nfc_device_get_data(nfc_device, NfcProtocolFelica));
        nfc_listener_start(felica_listener, NULL, NULL);

        error = felica_poller_sync_read(poller, felica_data, card_key);

        nfc_listener_stop(felica_listener);
        nfc_listener_free(felica_listener);

        nfc_free(listener);
        nfc_free(poller);
    }

    nfc_device_free(nfc_device);
    return error;
}

MU_TEST(felica_read) {
    FelicaData* felica_data = felica_alloc();
    FelicaError error = felica_do_request_response(felica_data, NULL);
    mu_assert(error == FelicaErrorNone, "felica_poller() failed");
    mu_assert(felica_data->data.fs.spad[4].SF1 == 0x01, "block[4].SF1 != 0x01");
    mu_assert(felica_data->data.fs.spad[4].SF2 == 0xB1, "block[4].SF2 != 0xB1");

    felica_free(felica_data);
}

MU_TEST(felica_read_auth) {
    FelicaData* felica_data = felica_alloc();
    FelicaCardKey card_key;
    memset(card_key.data, 0xFF, FELICA_DATA_BLOCK_SIZE);

    FelicaError error = felica_do_request_response(felica_data, &card_key);
    mu_assert(error == FelicaErrorNone, "felica_poller() failed");
    mu_assert(felica_data->data.fs.spad[4].SF1 == 0x00, "block[4].SF1 != 0x00");
    mu_assert(felica_data->data.fs.spad[4].SF2 == 0x00, "block[4].SF2 != 0x00");

    felica_free(felica_data);
}

MU_TEST(slix_file_with_capabilities_test) {
    NfcDevice* nfc_device_missed_cap = nfc_device_alloc();
    mu_assert(
        nfc_device_load(nfc_device_missed_cap, EXT_PATH("unit_tests/nfc/Slix_cap_missed.nfc")),
        "nfc_device_load() failed\r\n");

    NfcDevice* nfc_device_default_cap = nfc_device_alloc();
    mu_assert(
        nfc_device_load(nfc_device_default_cap, EXT_PATH("unit_tests/nfc/Slix_cap_default.nfc")),
        "nfc_device_load() failed\r\n");

    mu_assert(
        nfc_device_is_equal(nfc_device_missed_cap, nfc_device_default_cap),
        "nfc_device_is_equal() failed\r\n");

    nfc_device_free(nfc_device_default_cap);
    nfc_device_free(nfc_device_missed_cap);
}

NfcCommand slix_poller_set_password_callback(NfcGenericEventEx event, void* context) {
    furi_check(event.poller);
    furi_check(event.parent_event_data);
    furi_check(context);

    NfcCommand command = NfcCommandContinue;
    Iso15693_3PollerEvent* iso15_event = event.parent_event_data;
    SlixPoller* poller = event.poller;
    NfcTestSlixPollerSetPasswordContext* slix_ctx = context;

    if(iso15_event->type == Iso15693_3PollerEventTypeReady) {
        iso15693_3_copy(
            poller->data->iso15693_3_data, iso15693_3_poller_get_data(poller->iso15693_3_poller));

        if(slix_ctx->state == NfcTestSlixPollerSetPasswordStateGetRandomNumber) {
            slix_ctx->error = slix_poller_get_random_number(poller, &slix_ctx->random_number);
            if(slix_ctx->error != SlixErrorNone) {
                furi_thread_flags_set(slix_ctx->thread_id, NFC_TEST_FLAG_WORKER_DONE);
                command = NfcCommandStop;
            } else {
                slix_ctx->state = NfcTestSlixPollerSetPasswordStateSetPassword;
            }
        } else if(slix_ctx->state == NfcTestSlixPollerSetPasswordStateSetPassword) {
            slix_ctx->error = slix_poller_set_password(
                poller, SlixPasswordTypeRead, slix_ctx->password, slix_ctx->random_number);
            furi_thread_flags_set(slix_ctx->thread_id, NFC_TEST_FLAG_WORKER_DONE);
            command = NfcCommandStop;
        }
    } else {
        slix_ctx->error = slix_process_iso15693_3_error(iso15_event->data->error);
        furi_thread_flags_set(slix_ctx->thread_id, NFC_TEST_FLAG_WORKER_DONE);
        command = NfcCommandStop;
    }

    return command;
}

static void slix_set_password_test(const char* file_path, SlixPassword pass, bool correct_pass) {
    FURI_LOG_I(TAG, "Testing file: %s", file_path);

    Nfc* poller = nfc_alloc();
    Nfc* listener = nfc_alloc();

    NfcDevice* nfc_device = nfc_device_alloc();
    mu_assert(nfc_device_load(nfc_device, file_path), "nfc_device_load() failed\r\n");

    const SlixData* slix_data = nfc_device_get_data(nfc_device, NfcProtocolSlix);
    NfcListener* slix_listener = nfc_listener_alloc(listener, NfcProtocolSlix, slix_data);
    nfc_listener_start(slix_listener, NULL, NULL);

    SlixCapabilities slix_capabilities = slix_data->capabilities;

    NfcPoller* slix_poller = nfc_poller_alloc(poller, NfcProtocolSlix);

    NfcTestSlixPollerSetPasswordContext slix_poller_context = {
        .thread_id = furi_thread_get_current_id(),
        .state = NfcTestSlixPollerSetPasswordStateGetRandomNumber,
        .password = pass,
        .error = SlixErrorNone,
    };

    nfc_poller_start_ex(slix_poller, slix_poller_set_password_callback, &slix_poller_context);

    uint32_t flag =
        furi_thread_flags_wait(NFC_TEST_FLAG_WORKER_DONE, FuriFlagWaitAny, FuriWaitForever);
    mu_assert(flag == NFC_TEST_FLAG_WORKER_DONE, "Wrong thread flag\r\n");

    nfc_poller_stop(slix_poller);
    nfc_poller_free(slix_poller);
    nfc_listener_stop(slix_listener);
    nfc_listener_free(slix_listener);

    mu_assert(
        slix_poller_context.state == NfcTestSlixPollerSetPasswordStateSetPassword,
        "Poller failed before setting password\r\n");

    if((slix_capabilities == SlixCapabilitiesAcceptAllPasswords) || (correct_pass)) {
        mu_assert(slix_poller_context.error == SlixErrorNone, "Failed to set password\r\n");
    } else {
        mu_assert(
            slix_poller_context.error == SlixErrorTimeout,
            "Must have received SlixErrorTimeout\r\n");
    }

    nfc_device_free(nfc_device);
    nfc_free(listener);
    nfc_free(poller);
}

MU_TEST(slix_set_password_default_cap_correct_pass) {
    slix_set_password_test(EXT_PATH("unit_tests/nfc/Slix_cap_default.nfc"), 0x00000000, true);
}

MU_TEST(slix_set_password_default_cap_incorrect_pass) {
    slix_set_password_test(EXT_PATH("unit_tests/nfc/Slix_cap_default.nfc"), 0x12341234, false);
}

MU_TEST(slix_set_password_access_all_passwords_cap) {
    slix_set_password_test(
        EXT_PATH("unit_tests/nfc/Slix_cap_accept_all_pass.nfc"), 0x12341234, false);
}

#define TEXKOM_TEST_FRAME_SIZE (8)
#define TEXKOM_TEST_TK13_GAPS  (127)
#define TEXKOM_TEST_TK17_GAPS  (64)
#define TEXKOM_TEST_IMPULSE    (1)
#define TEXKOM_TEST_TK13_LONG  (17)
#define TEXKOM_TEST_TK13_SHORT (7)
/* The TK13 encoder writes both gaps of every bit and drops the trailing one afterwards, so
 * it momentarily needs one more slot than it returns. */
#define TEXKOM_TEST_MAX_GAPS   (TEXKOM_TEST_TK13_GAPS + 1)

/**
 * Gap trains are built here the way a tag builds them, from the timings in the Proxmark3
 * implementation (armsrc/hfops.c, HfEncodeTkm), and then handed to our decoder. Encoding from the
 * reference and decoding with the firmware means a transcription error in either direction shows
 * up rather than cancelling out.
 *
 * Both frames below are the examples in PM3's own `hf texkom sim` help text, so their checksums
 * are reference values and not something computed by the code under test.
 */
static const uint8_t texkom_test_tk13_frame[] = {0xFF, 0xFF, 0x63, 0x8C, 0x7D, 0xC4, 0x55, 0x53};
static const uint8_t texkom_test_tk17_frame[] = {0xFF, 0xFF, 0xCA, 0x17, 0xF3, 0x1E, 0xC5, 0x12};

/** TK17 gap pairs, one per two-bit value, as low times with the impulse added back on. */
static const uint8_t texkom_test_tk17_pairs[4][2] = {
    {25, 5}, // 00
    {12, 18}, // 01
    {17, 13}, // 10
    {7, 23}, // 11
};

/** Most significant bit first, two gaps per bit, long gap first for a one. */
static size_t texkom_test_encode_tk13(const uint8_t* frame, uint8_t* gaps) {
    size_t count = 0;

    for(size_t i = 0; i < TEXKOM_TEST_FRAME_SIZE; i++) {
        for(size_t bit = 0; bit < 8; bit++) {
            const bool one = (frame[i] << bit) & 0x80;
            gaps[count++] =
                TEXKOM_TEST_IMPULSE + (one ? TEXKOM_TEST_TK13_LONG : TEXKOM_TEST_TK13_SHORT);
            gaps[count++] =
                TEXKOM_TEST_IMPULSE + (one ? TEXKOM_TEST_TK13_SHORT : TEXKOM_TEST_TK13_LONG);
        }
    }

    // The gap after the frame's final impulse falls in the pause between repetitions and is
    // never measured, which is what leaves the last bit with only one gap.
    return count - 1;
}

/** Least significant bit pair first, two gaps per pair. */
static size_t texkom_test_encode_tk17(const uint8_t* frame, uint8_t* gaps) {
    size_t count = 0;

    for(size_t i = 0; i < TEXKOM_TEST_FRAME_SIZE; i++) {
        for(size_t bit = 0; bit < 8; bit += 2) {
            const uint8_t* pair = texkom_test_tk17_pairs[(frame[i] >> bit) & 0x03];
            gaps[count++] = TEXKOM_TEST_IMPULSE + pair[0];
            gaps[count++] = TEXKOM_TEST_IMPULSE + pair[1];
        }
    }

    return count;
}

static void texkom_test_decodes_to(
    const uint8_t* gaps,
    size_t count,
    const uint8_t* frame,
    TexkomType type,
    const char* what) {
    TexkomData* data = texkom_alloc();

    mu_assert(texkom_decode_intervals(data, gaps, count), what);
    mu_assert(memcmp(data->frame, frame, TEXKOM_TEST_FRAME_SIZE) == 0, "decoded the wrong frame");
    mu_assert_int_eq(type, data->type);
    mu_assert(texkom_is_crc_valid(data), "decoded frame has a bad checksum");

    texkom_free(data);
}

static void texkom_test_rejects(const uint8_t* gaps, size_t count, const char* what) {
    TexkomData* data = texkom_alloc();

    mu_assert(!texkom_decode_intervals(data, gaps, count), what);

    texkom_free(data);
}

MU_TEST(texkom_decode_tk13) {
    uint8_t gaps[TEXKOM_TEST_MAX_GAPS];
    const size_t count = texkom_test_encode_tk13(texkom_test_tk13_frame, gaps);

    mu_assert_int_eq(TEXKOM_TEST_TK13_GAPS, count);
    texkom_test_decodes_to(
        gaps, count, texkom_test_tk13_frame, TexkomTypeTk13, "TK13 did not round trip");

    // Every decoder compares gaps against each other, so a slower tag must decode the same.
    for(size_t i = 0; i < count; i++) {
        gaps[i] *= 2;
    }
    texkom_test_decodes_to(
        gaps, count, texkom_test_tk13_frame, TexkomTypeTk13, "TK13 is not scale invariant");
}

MU_TEST(texkom_decode_tk17) {
    uint8_t gaps[TEXKOM_TEST_MAX_GAPS];
    const size_t count = texkom_test_encode_tk17(texkom_test_tk17_frame, gaps);

    mu_assert_int_eq(TEXKOM_TEST_TK17_GAPS, count);
    // Covers all four bands: the UID below spans every two-bit value.
    texkom_test_decodes_to(
        gaps, count, texkom_test_tk17_frame, TexkomTypeTk17, "TK17 did not round trip");

    for(size_t i = 0; i < count; i++) {
        gaps[i] *= 4;
    }
    texkom_test_decodes_to(
        gaps, count, texkom_test_tk17_frame, TexkomTypeTk17, "TK17 is not scale invariant");
}

MU_TEST(texkom_decode_tk15) {
    uint8_t gaps[TEXKOM_TEST_MAX_GAPS];
    const size_t count = texkom_test_encode_tk13(texkom_test_tk13_frame, gaps);

    // TK15 is the same coding with timings too ragged for absolute thresholds. Gaps merely one
    // apart are not enough to get there - the TK13 decoder still separates those - so pull some
    // long gaps to the midpoint, which lands outside *both* tolerance bands. That makes this test
    // depend on the (hi - low) / 3 + 1 tolerance in texkom_decode_tk13: widen that divisor and
    // this fails rather than the decoder. The final gap is left alone, since it is the only
    // evidence for the last bit and jittering it legitimately flips that bit.
    for(size_t i = 0; i + 1 < count; i += 9) {
        if(gaps[i] == TEXKOM_TEST_IMPULSE + TEXKOM_TEST_TK13_LONG) {
            gaps[i] = (TEXKOM_TEST_TK13_LONG + TEXKOM_TEST_TK13_SHORT) / 2 + TEXKOM_TEST_IMPULSE;
        }
    }

    texkom_test_decodes_to(
        gaps, count, texkom_test_tk13_frame, TexkomTypeTk15, "TK15 fallback did not round trip");
}

MU_TEST(texkom_decode_mmbit) {
    // MMBIT keeps FF in the type byte and the one after it, leaving 3 bytes of UID at offset 4
    // and a checksum in the high nibble only.
    uint8_t frame[] = {0xFF, 0xFF, 0xFF, 0xFF, 0x12, 0x34, 0x56, 0x0A};
    TexkomData* data = texkom_alloc();

    data->type = TexkomTypeMmbit;
    memcpy(data->frame, frame, sizeof(frame));

    // The low nibble is payload, not checksum: it must survive an update and be ignored by the
    // check.
    texkom_update_crc(data);
    mu_assert_int_eq(0x0A, data->frame[7] & 0x0F);
    mu_assert(texkom_is_crc_valid(data), "MMBIT checksum rejected its own value");

    frame[7] = data->frame[7];
    texkom_free(data);

    uint8_t gaps[TEXKOM_TEST_MAX_GAPS];
    const size_t count = texkom_test_encode_tk13(frame, gaps);
    texkom_test_decodes_to(gaps, count, frame, TexkomTypeMmbit, "MMBIT did not round trip");
}

MU_TEST(texkom_decode_rejects_junk) {
    uint8_t gaps[TEXKOM_TEST_MAX_GAPS];
    size_t count = texkom_test_encode_tk13(texkom_test_tk13_frame, gaps);

    // One gap short of a TK13 frame is refused by the length gate before any decoder runs, which
    // is also what stops a short capture reaching the decoders' furi_check on the count.
    texkom_test_rejects(gaps, count - 1, "accepted a frame one gap short");

    // Gaps that all classify the same way cannot carry bits.
    memset(gaps, 10, sizeof(gaps));
    texkom_test_rejects(gaps, count, "accepted uniform gaps");

    // A frame whose preamble is not FF FF is noise, however well formed the gaps are.
    uint8_t bad_preamble[TEXKOM_TEST_FRAME_SIZE];
    memcpy(bad_preamble, texkom_test_tk13_frame, sizeof(bad_preamble));
    bad_preamble[0] = 0x7F;
    count = texkom_test_encode_tk13(bad_preamble, gaps);
    texkom_test_rejects(gaps, count, "accepted a frame without the preamble");

    // A type byte naming no known variant is rejected rather than saved as "unknown".
    uint8_t bad_type[TEXKOM_TEST_FRAME_SIZE];
    memcpy(bad_type, texkom_test_tk13_frame, sizeof(bad_type));
    bad_type[2] = 0x42;
    count = texkom_test_encode_tk13(bad_type, gaps);
    texkom_test_rejects(gaps, count, "accepted a frame with an unknown type byte");

    // TK17 pairs always span the same total; a lopsided split is none of the four bands.
    count = texkom_test_encode_tk17(texkom_test_tk17_frame, gaps);
    gaps[0] = 29;
    gaps[1] = 1;
    texkom_test_rejects(gaps, count, "accepted a lopsided TK17 pair");

    // A frame must name a variant that uses the coding it arrived in. This is the invariant that
    // lets everything downstream read the variant off the type byte, so both directions of
    // disagreement have to be refused.
    count = texkom_test_encode_tk17(texkom_test_tk13_frame, gaps);
    texkom_test_rejects(gaps, count, "accepted a TK13 type byte in TK17 coding");

    count = texkom_test_encode_tk13(texkom_test_tk17_frame, gaps);
    texkom_test_rejects(gaps, count, "accepted a TK17 type byte in TK13 coding");
}

MU_TEST(texkom_crc_reference_values) {
    TexkomData* data = texkom_alloc();

    // Both checksums below come from PM3's own help text, so they are reference values.
    data->type = TexkomTypeTk13;
    memcpy(data->frame, texkom_test_tk13_frame, TEXKOM_TEST_FRAME_SIZE);
    mu_assert(texkom_is_crc_valid(data), "TK13 reference checksum rejected");

    data->frame[3] ^= 0xFF;
    mu_assert(!texkom_is_crc_valid(data), "TK13 checksum accepted a changed UID");

    data->type = TexkomTypeTk17;
    memcpy(data->frame, texkom_test_tk17_frame, TEXKOM_TEST_FRAME_SIZE);
    mu_assert(texkom_is_crc_valid(data), "TK17 reference checksum rejected");

    data->frame[6] ^= 0xFF;
    mu_assert(!texkom_is_crc_valid(data), "TK17 checksum accepted a changed UID");

    // MMBIT has no reference frame in PM3's help text, so this literal is the only place the
    // expected value lives: nibble XOR of 12 34 56, inverted, in the high nibble.
    const uint8_t mmbit[] = {0xFF, 0xFF, 0xFF, 0xFF, 0x12, 0x34, 0x56, 0x00};
    data->type = TexkomTypeMmbit;
    memcpy(data->frame, mmbit, sizeof(mmbit));
    texkom_update_crc(data);
    mu_assert_int_eq(0x80, data->frame[7]);

    texkom_free(data);
}

MU_TEST(texkom_expected_crc) {
    TexkomData* data = texkom_alloc();
    uint8_t expected = 0;

    // The info screen prints this against the stored byte, so it has to be the whole byte and it
    // has to agree with what texkom_update_crc() would write.
    data->type = TexkomTypeTk13;
    memcpy(data->frame, texkom_test_tk13_frame, TEXKOM_TEST_FRAME_SIZE);
    const uint8_t stored = data->frame[TEXKOM_TEST_FRAME_SIZE - 1];
    data->frame[TEXKOM_TEST_FRAME_SIZE - 1] ^= 0xFF;
    mu_assert(texkom_get_expected_crc(data, &expected), "TK13 has no expected checksum");
    mu_assert_int_eq(stored, expected);

    // MMBIT owns only the high nibble, so the low one has to come back as it is stored - that is
    // what makes the printed byte comparable with the frame.
    const uint8_t mmbit[] = {0xFF, 0xFF, 0xFF, 0xFF, 0x12, 0x34, 0x56, 0x0A};
    data->type = TexkomTypeMmbit;
    memcpy(data->frame, mmbit, sizeof(mmbit));
    mu_assert(texkom_get_expected_crc(data, &expected), "MMBIT has no expected checksum");
    mu_assert_int_eq(0x8A, expected);

    // A variant with no checksum says so rather than making one up.
    data->type = TexkomTypeUnknown;
    mu_assert(!texkom_get_expected_crc(data, &expected), "Unknown invented a checksum");

    texkom_free(data);
}

MU_TEST(texkom_make_blank_frames) {
    TexkomData* data = texkom_alloc();

    // What Add Manually generates has to be a frame the load path would accept, because the user
    // saves it and reads it back: FF FF markers, the variant's own type byte, and a checksum that
    // agrees with the UID.
    mu_assert(texkom_make_blank(data, TexkomTypeTk13), "TK13 refused");
    mu_assert_int_eq(TexkomTypeTk13, data->type);
    mu_assert_int_eq(0xFF, data->frame[0]);
    mu_assert_int_eq(0xFF, data->frame[1]);
    mu_assert_int_eq(0x63, data->frame[2]);
    mu_assert(texkom_is_crc_valid(data), "TK13 blank has a bad checksum");

    // TK15 is the same frame as TK13 - the variants differ in timing, not content.
    uint8_t tk13_frame[TEXKOM_TEST_FRAME_SIZE];
    memcpy(tk13_frame, data->frame, TEXKOM_TEST_FRAME_SIZE);
    mu_assert(texkom_make_blank(data, TexkomTypeTk15), "TK15 refused");
    mu_assert(memcmp(tk13_frame, data->frame, TEXKOM_TEST_FRAME_SIZE) == 0, "TK15 differs");

    mu_assert(texkom_make_blank(data, TexkomTypeTk17), "TK17 refused");
    mu_assert_int_eq(0xCA, data->frame[2]);
    mu_assert(texkom_is_crc_valid(data), "TK17 blank has a bad checksum");

    // MMBIT spends frame[3] on a second marker, which the load path checks for.
    mu_assert(texkom_make_blank(data, TexkomTypeMmbit), "MMBIT refused");
    mu_assert_int_eq(0xFF, data->frame[2]);
    mu_assert_int_eq(0xFF, data->frame[3]);
    mu_assert(texkom_is_crc_valid(data), "MMBIT blank has a bad checksum");

    // A blank still has to take a UID of the variant's own length and stay consistent.
    const uint8_t uid[] = {0xAA, 0xBB, 0xCC};
    mu_assert(texkom_set_uid(data, uid, TEXKOM_MMBIT_UID_SIZE), "MMBIT blank refused a UID");
    mu_assert(texkom_is_crc_valid(data), "UID on a blank left a bad checksum");

    // Unknown names no variant, so there is nothing to lay down.
    mu_assert(!texkom_make_blank(data, TexkomTypeUnknown), "Unknown accepted");
    mu_assert(!texkom_make_blank(data, TexkomTypeNum), "Out-of-range type accepted");

    texkom_free(data);
}

MU_TEST(texkom_uid_accessors) {
    TexkomData* data = texkom_alloc();
    size_t uid_len = 0;

    // Every variant but MMBIT keeps a 4-byte UID at offset 3.
    data->type = TexkomTypeTk13;
    memcpy(data->frame, texkom_test_tk13_frame, TEXKOM_TEST_FRAME_SIZE);
    const uint8_t* uid = texkom_get_uid(data, &uid_len);
    mu_assert_int_eq(TEXKOM_UID_SIZE, uid_len);
    mu_assert(uid == &data->frame[TEXKOM_UID_OFFSET], "TK13 UID is not at offset 3");

    // Setting a UID of the right length has to leave the checksum consistent, which is what the
    // Edit UID screen relies on.
    const uint8_t replacement[] = {0x11, 0x22, 0x33, 0x44};
    mu_assert(texkom_set_uid(data, replacement, sizeof(replacement)), "TK13 set_uid refused");
    mu_assert(memcmp(&data->frame[TEXKOM_UID_OFFSET], replacement, 4) == 0, "UID not stored");
    mu_assert(texkom_is_crc_valid(data), "set_uid left a bad checksum");

    // A length the variant does not use is refused rather than written somewhere else.
    mu_assert(!texkom_set_uid(data, replacement, 3), "TK13 accepted a 3-byte UID");
    mu_assert(!texkom_set_uid(data, replacement, 0), "TK13 accepted an empty UID");

    // MMBIT keeps 3 bytes at offset 4, and its low checksum nibble is payload.
    data->type = TexkomTypeMmbit;
    uid = texkom_get_uid(data, &uid_len);
    mu_assert_int_eq(TEXKOM_MMBIT_UID_SIZE, uid_len);
    mu_assert(uid == &data->frame[TEXKOM_MMBIT_UID_OFFSET], "MMBIT UID is not at offset 4");

    data->frame[7] = 0x0A;
    mu_assert(texkom_set_uid(data, replacement, TEXKOM_MMBIT_UID_SIZE), "MMBIT set_uid refused");
    mu_assert_int_eq(0x0A, data->frame[7] & 0x0F);
    mu_assert(texkom_is_crc_valid(data), "MMBIT set_uid left a bad checksum");
    mu_assert(!texkom_set_uid(data, replacement, 4), "MMBIT accepted a 4-byte UID");

    texkom_free(data);
}

static void texkom_file_test(TexkomType type, const uint8_t* frame) {
    NfcDevice* nfc_device = nfc_device_alloc();
    TexkomData* data = texkom_alloc();

    data->type = type;
    memcpy(data->frame, frame, TEXKOM_TEST_FRAME_SIZE);

    nfc_device_set_data(nfc_device, NfcProtocolTexkom, data);
    nfc_test_save_and_load(nfc_device);

    texkom_free(data);
    nfc_device_free(nfc_device);
}

MU_TEST(texkom_file_tests) {
    // MMBIT is the interesting one: its 3-byte UID is the shortest any protocol writes to the
    // shared Uid key, and the loader sets the UID before the frame, when the type is not yet
    // known.
    const uint8_t mmbit[] = {0xFF, 0xFF, 0xFF, 0xFF, 0x12, 0x34, 0x56, 0x80};

    texkom_file_test(TexkomTypeTk13, texkom_test_tk13_frame);
    texkom_file_test(TexkomTypeTk15, texkom_test_tk13_frame);
    texkom_file_test(TexkomTypeTk17, texkom_test_tk17_frame);
    texkom_file_test(TexkomTypeMmbit, mmbit);
}

static void mf_desfire_file_round_trip_case(bool with_free_mem, bool with_payloads) {
    NfcDevice* nfc_device = nfc_device_alloc();
    MfDesfireData* data = mf_desfire_alloc();
    mf_desfire_reset(data);

    const uint8_t uid[7] = {0x04, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
    iso14443_4a_set_uid(data->iso14443_4a_data, uid, sizeof(uid));
    data->iso14443_4a_data->iso14443_3a_data->atqa[0] = 0x44;
    data->iso14443_4a_data->iso14443_3a_data->atqa[1] = 0x03;
    data->iso14443_4a_data->iso14443_3a_data->sak = 0x20;
    data->iso14443_4a_data->ats_data.t0 = 0x75;
    data->iso14443_4a_data->ats_data.ta_1 = 0x77;
    data->iso14443_4a_data->ats_data.tb_1 = 0x81;
    data->iso14443_4a_data->ats_data.tc_1 = 0x02;
    const uint8_t hist[4] = {0x80, 0x01, 0x02, 0x03};
    simple_array_init(data->iso14443_4a_data->ats_data.t1_tk, sizeof(hist));
    memcpy(simple_array_get_data(data->iso14443_4a_data->ats_data.t1_tk), hist, sizeof(hist));
    data->iso14443_4a_data->ats_data.tl = 1 + 1 + 3 + sizeof(hist);

    data->version.hw_vendor = 0x04;
    data->version.hw_major = 0x01;
    data->version.hw_storage = 0x1A;
    memcpy(data->version.uid, uid, sizeof(uid));

    data->free_memory.is_present = with_free_mem;
    data->free_memory.bytes_free = with_free_mem ? 4096 : 0;

    data->master_key_settings.change_key_id = 0x00;
    data->master_key_settings.is_config_changeable = true;
    data->master_key_settings.is_free_create_delete = true;
    data->master_key_settings.is_free_directory_list = true;
    data->master_key_settings.is_master_key_changeable = true;
    data->master_key_settings.flags = 0x01;
    data->master_key_settings.max_keys = 1;
    simple_array_init(data->master_key_versions, 1);
    *(MfDesfireKeyVersion*)simple_array_get(data->master_key_versions, 0) = 0x00;

    const uint32_t app_count = 3;
    simple_array_init(data->application_ids, app_count);
    simple_array_init(data->applications, app_count);

    for(uint32_t a = 0; a < app_count; a++) {
        MfDesfireApplicationId* app_id = simple_array_get(data->application_ids, a);
        app_id->data[0] = 0xA0;
        app_id->data[1] = 0x00;
        app_id->data[2] = (uint8_t)(a + 1);

        MfDesfireApplication* app = simple_array_get(data->applications, a);
        app->key_settings.change_key_id = 0x00;
        app->key_settings.is_config_changeable = true;
        app->key_settings.is_free_create_delete = false;
        app->key_settings.is_free_directory_list = true;
        app->key_settings.is_master_key_changeable = true;
        app->key_settings.flags = 0x02;
        app->key_settings.max_keys = 1;
        simple_array_init(app->key_versions, 1);
        *(MfDesfireKeyVersion*)simple_array_get(app->key_versions, 0) = (uint8_t)(a + 1);

        // Leave middle application without files to verify forward-only File IDs probe
        if(a == 1) continue;

        const uint32_t file_count = 2;
        simple_array_init(app->file_ids, file_count);
        simple_array_init(app->file_settings, file_count);
        simple_array_init(app->file_data, file_count);

        for(uint32_t f = 0; f < file_count; f++) {
            *(MfDesfireFileId*)simple_array_get(app->file_ids, f) = (MfDesfireFileId)f;
            MfDesfireFileSettings* fs = simple_array_get(app->file_settings, f);
            fs->type = MfDesfireFileTypeStandard;
            fs->comm = MfDesfireFileCommunicationSettingsPlaintext;
            fs->access_rights_len = 1;
            fs->access_rights[0] = 0xEEEE;
            fs->data.size = 8;

            if(with_payloads) {
                MfDesfireFileData* fd = simple_array_get(app->file_data, f);
                simple_array_init(fd->data, 8);
                uint8_t* p = simple_array_get_data(fd->data);
                for(uint32_t b = 0; b < 8; b++) {
                    p[b] = (uint8_t)((a << 4) | (f << 2) | b);
                }
            }
        }
    }

    nfc_device_set_data(nfc_device, NfcProtocolMfDesfire, data);
    nfc_test_save_and_load(nfc_device);

    mf_desfire_free(data);
    nfc_device_free(nfc_device);
}

MU_TEST(mf_desfire_file_round_trip_test) {
    mf_desfire_file_round_trip_case(true, true);
    mf_desfire_file_round_trip_case(false, false);
}

MU_TEST(iso14443_4a_file_round_trip_test) {
    NfcDevice* nfc_device = nfc_device_alloc();
    Iso14443_4aData* data = iso14443_4a_alloc();
    iso14443_4a_reset(data);

    const uint8_t uid[4] = {0x11, 0x22, 0x33, 0x44};
    iso14443_4a_set_uid(data, uid, sizeof(uid));
    data->iso14443_3a_data->atqa[0] = 0x04;
    data->iso14443_3a_data->atqa[1] = 0x00;
    data->iso14443_3a_data->sak = 0x20;
    data->ats_data.t0 = 0x75;
    data->ats_data.ta_1 = 0x77;
    data->ats_data.tb_1 = 0x81;
    data->ats_data.tc_1 = 0x02;
    const uint8_t hist[3] = {0xAA, 0xBB, 0xCC};
    simple_array_init(data->ats_data.t1_tk, sizeof(hist));
    memcpy(simple_array_get_data(data->ats_data.t1_tk), hist, sizeof(hist));
    data->ats_data.tl = 1 + 1 + 3 + sizeof(hist);

    nfc_device_set_data(nfc_device, NfcProtocolIso14443_4a, data);
    nfc_test_save_and_load(nfc_device);

    // Also test minimal ATS without T0/TA1/TB1/TC1/T1..Tk
    iso14443_4a_reset(data);
    iso14443_4a_set_uid(data, uid, sizeof(uid));
    data->iso14443_3a_data->atqa[0] = 0x04;
    data->iso14443_3a_data->atqa[1] = 0x00;
    data->iso14443_3a_data->sak = 0x20;
    nfc_device_set_data(nfc_device, NfcProtocolIso14443_4a, data);
    nfc_test_save_and_load(nfc_device);

    iso14443_4a_free(data);
    nfc_device_free(nfc_device);
}

MU_TEST(iso15693_3_file_round_trip_test) {
    NfcDevice* nfc_device = nfc_device_alloc();
    Iso15693_3Data* data = iso15693_3_alloc();
    iso15693_3_reset(data);

    const uint8_t uid[8] = {0xE0, 0x04, 0x01, 0x00, 0x11, 0x22, 0x33, 0x44};
    iso15693_3_set_uid(data, uid, sizeof(uid));
    data->system_info.flags = ISO15693_3_SYSINFO_FLAG_DSFID | ISO15693_3_SYSINFO_FLAG_AFI |
                              ISO15693_3_SYSINFO_FLAG_IC_REF | ISO15693_3_SYSINFO_FLAG_MEMORY;
    data->system_info.dsfid = 0x12;
    data->system_info.afi = 0x34;
    data->system_info.ic_ref = 0x03;
    data->system_info.block_count = 4;
    data->system_info.block_size = 4;
    data->settings.lock_bits.dsfid = true;
    data->settings.lock_bits.afi = false;
    simple_array_init(data->block_data, 16);
    for(size_t i = 0; i < 16; i++) {
        ((uint8_t*)simple_array_get_data(data->block_data))[i] = (uint8_t)i;
    }
    simple_array_init(data->block_security, 4);
    for(size_t i = 0; i < 4; i++) {
        ((uint8_t*)simple_array_get_data(data->block_security))[i] = (uint8_t)(i & 1);
    }

    nfc_device_set_data(nfc_device, NfcProtocolIso15693_3, data);
    nfc_test_save_and_load(nfc_device);

    iso15693_3_free(data);
    nfc_device_free(nfc_device);
}

MU_TEST(slix_file_round_trip_test) {
    NfcDevice* nfc_device = nfc_device_alloc();
    SlixData* data = slix_alloc();
    slix_reset(data);

    const uint8_t uid[8] = {0xE0, 0x04, 0x01, 0x08, 0x11, 0x22, 0x33, 0x44};
    slix_set_uid(data, uid, sizeof(uid));
    data->iso15693_3_data->system_info.flags = ISO15693_3_SYSINFO_FLAG_DSFID;
    data->iso15693_3_data->system_info.dsfid = 0x05;
    data->capabilities = SlixCapabilitiesAcceptAllPasswords;
    data->passwords[SlixPasswordTypeRead] = 0x11223344U;
    data->passwords[SlixPasswordTypeWrite] = 0x55667788U;
    data->passwords[SlixPasswordTypePrivacy] = 0x99AABBCCU;
    data->passwords[SlixPasswordTypeDestroy] = 0xDDEEFF00U;
    data->passwords[SlixPasswordTypeEasAfi] = 0x12345678U;
    data->privacy = true;
    data->system_info.protection.pointer = 0x10;
    data->system_info.protection.condition = 0x03;
    data->system_info.lock_bits.eas = true;
    data->system_info.lock_bits.ppl = true;

    nfc_device_set_data(nfc_device, NfcProtocolSlix, data);
    nfc_test_save_and_load(nfc_device);

    slix_free(data);
    nfc_device_free(nfc_device);
}

MU_TEST(nfc_out_of_order_file_load_test) {
    static const char ooo_desfire[] =
        "Filetype: Flipper NFC device\n"
        "Version: 4\n"
        "Device type: Mifare DESFire\n"
        "UID: 04 11 22 33 44 55 66\n"
        "ATQA: 03 44\n"
        "SAK: 20\n"
        "T0: 75\n"
        "TA(1): 77\n"
        "TB(1): 81\n"
        "TC(1): 02\n"
        "PICC Version: 04 01 01 01 00 1A 05 04 01 01 01 04 1A 05 04 11 22 33 44 55 66 00 00 00 00 00 01 23\n"
        "PICC Change Key ID: 00\n"
        "PICC Config Changeable: true\n"
        "PICC Free Create Delete: true\n"
        "PICC Free Directory List: true\n"
        "PICC Key Changeable: true\n"
        "PICC Max Keys: 01\n"
        "PICC Key 0 Version: 00\n"
        "Application Count: 1\n"
        "Application IDs: 01 02 03\n"
        "Application 010203 Change Key ID: 00\n"
        "Application 010203 Config Changeable: true\n"
        "Application 010203 Free Create Delete: false\n"
        "Application 010203 Free Directory List: true\n"
        "Application 010203 Key Changeable: true\n"
        "Application 010203 Max Keys: 01\n"
        "Application 010203 Key 0 Version: 01\n"
        "Application 010203 File IDs: 00\n"
        "Application 010203 File 0: DE AD BE EF\n"
        "Application 010203 File 0 Type: 00\n"
        "Application 010203 File 0 Communication Settings: 00\n"
        "Application 010203 File 0 Access Rights: EE EE\n"
        "Application 010203 File 0 Size: 4\n"
        "PICC Free Memory: 2048\n";

    File* file = storage_file_alloc(nfc_test->storage);
    mu_assert(
        storage_file_open(file, NFC_TEST_NFC_DEV_PATH, FSAM_WRITE, FSOM_CREATE_ALWAYS),
        "storage_file_open() failed\r\n");
    mu_assert(
        storage_file_write(file, ooo_desfire, sizeof(ooo_desfire) - 1) == sizeof(ooo_desfire) - 1,
        "storage_file_write() failed\r\n");
    storage_file_close(file);
    storage_file_free(file);

    NfcDevice* dev = nfc_device_alloc();
    mu_assert(
        nfc_device_load(dev, NFC_TEST_NFC_DEV_PATH),
        "nfc_device_load() failed on out-of-order DESFire\r\n");

    const MfDesfireData* loaded = nfc_device_get_data(dev, NfcProtocolMfDesfire);
    mu_assert(loaded->free_memory.is_present, "out-of-order PICC Free Memory not loaded\r\n");
    mu_assert_int_eq(2048, loaded->free_memory.bytes_free);

    const MfDesfireApplication* app = simple_array_cget(loaded->applications, 0);
    const MfDesfireFileData* fd = simple_array_cget(app->file_data, 0);
    mu_assert_int_eq(4, simple_array_get_count(fd->data));
    const uint8_t expected_fd[4] = {0xDE, 0xAD, 0xBE, 0xEF};
    mu_assert(
        memcmp(simple_array_cget_data(fd->data), expected_fd, sizeof(expected_fd)) == 0,
        "out-of-order DESFire file payload mismatch\r\n");

    mu_assert(
        storage_simply_remove(nfc_test->storage, NFC_TEST_NFC_DEV_PATH),
        "storage_simply_remove() failed\r\n");

    nfc_device_free(dev);
}

typedef struct {
    const uint8_t* payload256;
    Iso14443_3aError overflow_error;
    Iso14443_3aError send_error;
    bool listener_handled;
} Iso14443_3aListener256bTestCtx;

static NfcCommand iso14443_3a_listener_256b_cb(NfcGenericEvent event, void* context) {
    Iso14443_3aListener256bTestCtx* ctx = context;
    Iso14443_3aListenerEvent* iso_event = event.event_data;

    if(iso_event->type == Iso14443_3aListenerEventTypeReceivedStandardFrame) {
        BitBuffer* tx_buf = bit_buffer_alloc(260);
        uint8_t oversized[257];
        memset(oversized, 0x33, sizeof(oversized));
        bit_buffer_copy_bytes(tx_buf, oversized, sizeof(oversized));
        ctx->overflow_error = iso14443_3a_listener_send_standard_frame(event.instance, tx_buf);

        bit_buffer_copy_bytes(tx_buf, ctx->payload256, 256);
        ctx->send_error = iso14443_3a_listener_send_standard_frame(event.instance, tx_buf);
        ctx->listener_handled = true;
        bit_buffer_free(tx_buf);
    }

    return NfcCommandContinue;
}

typedef struct {
    FuriThreadId thread_id;
    Iso14443_3aError poller_error;
    uint8_t rx_data[258];
    size_t rx_len;
} Iso14443_3aPoller256bTestCtx;

static NfcCommand iso14443_3a_poller_256b_cb(NfcGenericEvent event, void* context) {
    Iso14443_3aPoller256bTestCtx* ctx = context;
    Iso14443_3aPollerEvent* iso_event = event.event_data;

    if(iso_event->type == Iso14443_3aPollerEventTypeReady) {
        BitBuffer* tx_buf = bit_buffer_alloc(16);
        BitBuffer* rx_buf = bit_buffer_alloc(258);
        const uint8_t req[3] = {0x3A, 0x00, 0x3F};
        bit_buffer_copy_bytes(tx_buf, req, sizeof(req));

        ctx->poller_error = iso14443_3a_poller_send_standard_frame(
            event.instance, tx_buf, rx_buf, ISO14443_3A_FDT_LISTEN_FC);
        if(ctx->poller_error == Iso14443_3aErrorNone) {
            ctx->rx_len = bit_buffer_get_size_bytes(rx_buf);
            if(ctx->rx_len <= sizeof(ctx->rx_data)) {
                bit_buffer_write_bytes(rx_buf, ctx->rx_data, ctx->rx_len);
            }
        }

        bit_buffer_free(rx_buf);
        bit_buffer_free(tx_buf);
        furi_thread_flags_set(ctx->thread_id, NFC_TEST_FLAG_WORKER_DONE);
        return NfcCommandStop;
    }

    return NfcCommandContinue;
}

MU_TEST(iso14443_3a_listener_256b_crc_test) {
    Nfc* poller = nfc_alloc();
    Nfc* listener = nfc_alloc();

    Iso14443_3aData iso14443_3a_listener_data = {
        .uid_len = 7,
        .uid = {0x04, 0x51, 0x5C, 0xFA, 0x6F, 0x73, 0x81},
        .atqa = {0x44, 0x00},
        .sak = 0x00,
    };

    uint8_t payload256[256];
    for(size_t i = 0; i < sizeof(payload256); i++) {
        payload256[i] = (uint8_t)(i ^ 0xA5U);
    }

    Iso14443_3aListener256bTestCtx listener_ctx = {
        .payload256 = payload256,
        .overflow_error = Iso14443_3aErrorNone,
        .send_error = Iso14443_3aErrorCommunication,
        .listener_handled = false,
    };
    Iso14443_3aPoller256bTestCtx poller_ctx = {
        .thread_id = furi_thread_get_current_id(),
        .poller_error = Iso14443_3aErrorCommunication,
        .rx_len = 0,
    };

    NfcListener* iso3_listener =
        nfc_listener_alloc(listener, NfcProtocolIso14443_3a, &iso14443_3a_listener_data);
    nfc_listener_start(iso3_listener, iso14443_3a_listener_256b_cb, &listener_ctx);

    NfcPoller* iso3_poller = nfc_poller_alloc(poller, NfcProtocolIso14443_3a);
    nfc_poller_start(iso3_poller, iso14443_3a_poller_256b_cb, &poller_ctx);

    furi_thread_flags_wait(NFC_TEST_FLAG_WORKER_DONE, FuriFlagWaitAny, FuriWaitForever);

    nfc_poller_stop(iso3_poller);
    nfc_poller_free(iso3_poller);
    nfc_listener_stop(iso3_listener);
    nfc_listener_free(iso3_listener);
    nfc_free(listener);
    nfc_free(poller);

    mu_assert(listener_ctx.listener_handled, "Listener did not receive standard frame\r\n");
    mu_assert_int_eq(Iso14443_3aErrorBufferOverflow, listener_ctx.overflow_error);
    mu_assert_int_eq(Iso14443_3aErrorNone, listener_ctx.send_error);
    mu_assert_int_eq(Iso14443_3aErrorNone, poller_ctx.poller_error);
    mu_assert_int_eq(256, poller_ctx.rx_len);
    mu_assert(
        memcmp(poller_ctx.rx_data, payload256, sizeof(payload256)) == 0,
        "256-byte listener reply payload mismatch\r\n");
}

MU_TEST(iso14443a_listener_tx_timeout_scaling_test) {
    mu_assert_int_eq(10, furi_hal_nfc_iso14443a_listener_tx_timeout_ms(0));
    mu_assert_int_eq(11, furi_hal_nfc_iso14443a_listener_tx_timeout_ms(4));
    mu_assert_int_eq(11, furi_hal_nfc_iso14443a_listener_tx_timeout_ms(7));
    mu_assert_int_eq(11, furi_hal_nfc_iso14443a_listener_tx_timeout_ms(16));
    mu_assert_int_eq(20, furi_hal_nfc_iso14443a_listener_tx_timeout_ms(117U * 8U));
    mu_assert_int_eq(21, furi_hal_nfc_iso14443a_listener_tx_timeout_ms(118U * 8U));
    mu_assert_int_eq(32, furi_hal_nfc_iso14443a_listener_tx_timeout_ms(258U * 8U));
    mu_assert(
        furi_hal_nfc_iso14443a_listener_tx_timeout_ms(SIZE_MAX) == UINT32_MAX,
        "SIZE_MAX timeout did not clamp to UINT32_MAX\r\n");
}

typedef struct {
    const uint8_t* expected_data;
    const uint8_t* expected_parity;
    size_t count;
    bool ok;
} NfcTrace258TestCtx;

static bool nfc_trace_258_read_cb(
    uint32_t timestamp_fc,
    bool is_response,
    size_t bits,
    const uint8_t* data,
    const uint8_t* parity,
    void* context) {
    NfcTrace258TestCtx* ctx = context;
    if(bits != 258U * 8U || memcmp(data, ctx->expected_data, 258) != 0) {
        ctx->ok = false;
        return false;
    }
    if(ctx->count == 0) {
        if(timestamp_fc != 1000 || !is_response || parity != NULL) {
            ctx->ok = false;
            return false;
        }
    } else if(ctx->count == 1) {
        if(timestamp_fc != 2000 || is_response || parity == NULL ||
           memcmp(parity, ctx->expected_parity, 33) != 0) {
            ctx->ok = false;
            return false;
        }
    }
    ctx->count++;
    return true;
}

MU_TEST(nfc_emu_trace_258b_frame_test) {
    NfcTrace* trace = nfc_trace_alloc();
    mu_assert(trace != NULL, "nfc_trace_alloc() failed\r\n");

    uint8_t frame258[258];
    uint8_t parity258[33];
    for(size_t i = 0; i < sizeof(frame258); i++) {
        frame258[i] = (uint8_t)(i ^ 0x5AU);
    }
    memset(parity258, 0xA5, sizeof(parity258));

    nfc_trace_append(trace, 1000, true, frame258, NULL, sizeof(frame258) * 8U);
    mu_assert_int_eq(1, nfc_trace_count(trace));

    nfc_trace_append(trace, 2000, false, frame258, parity258, sizeof(frame258) * 8U);
    mu_assert_int_eq(2, nfc_trace_count(trace));

    uint8_t frame259[259];
    memset(frame259, 0xCC, sizeof(frame259));
    nfc_trace_append(trace, 3000, true, frame259, NULL, sizeof(frame259) * 8U);
    mu_assert_int_eq(2, nfc_trace_count(trace));

    NfcTrace258TestCtx ctx = {
        .expected_data = frame258,
        .expected_parity = parity258,
        .count = 0,
        .ok = true,
    };
    size_t visited = nfc_trace_read_entries(trace, nfc_trace_258_read_cb, &ctx);
    mu_assert_int_eq(2, visited);
    mu_assert_int_eq(2, ctx.count);
    mu_assert(ctx.ok, "258-byte trace frame verification failed\r\n");
    mu_assert_int_eq(0, nfc_trace_count(trace));

    nfc_trace_free(trace);
}

MU_TEST_SUITE(nfc) {
    nfc_test_alloc();

    MU_RUN_TEST(iso14443_3a_reader);
    MU_RUN_TEST(mf_ultralight_11_reader);
    MU_RUN_TEST(mf_ultralight_21_reader);
    MU_RUN_TEST(ntag_215_reader);
    MU_RUN_TEST(ntag_216_reader);
    MU_RUN_TEST(ntag_213_locked_reader);
    MU_RUN_TEST(mf_ultralight_c_reader);

    MU_RUN_TEST(mf_ultralight_write);

    MU_RUN_TEST(iso14443_3a_4b_file_test);
    MU_RUN_TEST(iso14443_3a_7b_file_test);

    MU_RUN_TEST(mf_ultralight_file_test);
    MU_RUN_TEST(mf_ultralight_ev1_11_file_test);
    MU_RUN_TEST(mf_ultralight_ev1_h11_file_test);
    MU_RUN_TEST(mf_ultralight_ev1_21_file_test);
    MU_RUN_TEST(mf_ultralight_ev1_h21_file_test);
    MU_RUN_TEST(mf_ultralight_ntag_203_file_test);
    MU_RUN_TEST(mf_ultralight_ntag_213_file_test);
    MU_RUN_TEST(mf_ultralight_ntag_215_file_test);
    MU_RUN_TEST(mf_ultralight_ntag_216_file_test);
    MU_RUN_TEST(mf_ultralight_ntag_i2c_1k_file_test);
    MU_RUN_TEST(mf_ultralight_ntag_i2c_2k_file_test);
    MU_RUN_TEST(mf_ultralight_ntag_i2c_plus_1k_file_test);
    MU_RUN_TEST(mf_ultralight_ntag_i2c_plus_2k_file_test);

    MU_RUN_TEST(mf_classic_mini_file_test);
    MU_RUN_TEST(mf_classic_1k_4b_file_test);
    MU_RUN_TEST(mf_classic_1k_7b_file_test);
    MU_RUN_TEST(mf_classic_4k_4b_file_test);
    MU_RUN_TEST(mf_classic_4k_7b_file_test);

    MU_RUN_TEST(mf_classic_reader);
    MU_RUN_TEST(mf_classic_write);
    MU_RUN_TEST(mf_classic_value_block);
    MU_RUN_TEST(mf_classic_send_frame_test);
    MU_RUN_TEST(mf_classic_dict_test);
    MU_RUN_TEST(mf_classic_dict_readonly_test);
    MU_RUN_TEST(mf_classic_nested_dict_resume_test);
    MU_RUN_TEST(felica_read);
    MU_RUN_TEST(felica_read_auth);

    MU_RUN_TEST(slix_file_with_capabilities_test);
    MU_RUN_TEST(slix_set_password_default_cap_correct_pass);
    MU_RUN_TEST(slix_set_password_default_cap_incorrect_pass);
    MU_RUN_TEST(slix_set_password_access_all_passwords_cap);

    MU_RUN_TEST(texkom_decode_tk13);
    MU_RUN_TEST(texkom_decode_tk15);
    MU_RUN_TEST(texkom_decode_tk17);
    MU_RUN_TEST(texkom_decode_mmbit);
    MU_RUN_TEST(texkom_decode_rejects_junk);
    MU_RUN_TEST(texkom_crc_reference_values);
    MU_RUN_TEST(texkom_expected_crc);
    MU_RUN_TEST(texkom_make_blank_frames);
    MU_RUN_TEST(texkom_uid_accessors);
    MU_RUN_TEST(texkom_file_tests);

    MU_RUN_TEST(mf_desfire_file_round_trip_test);
    MU_RUN_TEST(iso14443_4a_file_round_trip_test);
    MU_RUN_TEST(iso15693_3_file_round_trip_test);
    MU_RUN_TEST(slix_file_round_trip_test);
    MU_RUN_TEST(nfc_out_of_order_file_load_test);
    MU_RUN_TEST(iso14443_3a_listener_256b_crc_test);
    MU_RUN_TEST(iso14443a_listener_tx_timeout_scaling_test);
    MU_RUN_TEST(nfc_emu_trace_258b_frame_test);

    nfc_test_free();
}

int run_minunit_test_nfc(void) {
    MU_RUN_SUITE(nfc);
    return MU_EXIT_CODE;
}

TEST_API_DEFINE(run_minunit_test_nfc)
