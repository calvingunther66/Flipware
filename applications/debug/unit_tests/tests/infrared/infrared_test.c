#include <furi.h>
#include <flipper_format.h>
#include <infrared.h>
#include <infrared_worker.h>
#include <common/infrared_common_i.h>
#include <lib/infrared/signal/infrared_brute_force.h>
#include <lib/infrared/signal/infrared_signal.h>
#include <applications/main/infrared/infrared_remote.c>
#include "../test.h" // IWYU pragma: keep

#define IR_TEST_FILES_DIR           EXT_PATH("unit_tests/infrared/")
#define IR_TEST_FILE_PREFIX         "test_"
#define IR_TEST_FILE_SUFFIX         ".irtest"
#define IR_BF_TEST_TMP_DIR          EXT_PATH(".tmp/unit_tests/infrared")
#define IR_BF_TEST_TMP_FILEPATH     IR_BF_TEST_TMP_DIR "/bf_validate.ir"
#define IR_REMOTE_TEST_TMP_PATH     IR_BF_TEST_TMP_DIR "/remote_test.ir"
#define IR_REMOTE_TEST_CORRUPT_PATH IR_BF_TEST_TMP_DIR "/remote_corrupt.ir"

typedef struct {
    InfraredDecoderHandler* decoder_handler;
    InfraredEncoderHandler* encoder_handler;
    FuriString* file_path;
    FlipperFormat* ff;
    InfraredBruteForce* brutedb;
} InfraredTest;

static InfraredTest* test;

static void infrared_test_alloc(void) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    test = malloc(sizeof(InfraredTest));
    test->decoder_handler = infrared_alloc_decoder();
    test->encoder_handler = infrared_alloc_encoder();
    test->ff = flipper_format_buffered_file_alloc(storage);
    test->file_path = furi_string_alloc();
    test->brutedb = infrared_brute_force_alloc();
}

static void infrared_test_free(void) {
    furi_check(test);
    infrared_free_decoder(test->decoder_handler);
    infrared_free_encoder(test->encoder_handler);
    infrared_brute_force_free(test->brutedb);
    flipper_format_free(test->ff);
    furi_string_free(test->file_path);
    furi_record_close(RECORD_STORAGE);
    free(test);
    test = NULL;
}

static bool infrared_test_prepare_file(const char* protocol_name) {
    FuriString* file_type;
    file_type = furi_string_alloc();
    bool success = false;

    furi_string_printf(
        test->file_path,
        "%s%s%s%s",
        IR_TEST_FILES_DIR,
        IR_TEST_FILE_PREFIX,
        protocol_name,
        IR_TEST_FILE_SUFFIX);

    do {
        uint32_t format_version;
        if(!flipper_format_buffered_file_open_existing(
               test->ff, furi_string_get_cstr(test->file_path)))
            break;
        if(!flipper_format_read_header(test->ff, file_type, &format_version)) break;
        if(furi_string_cmp_str(file_type, "IR tests file") || format_version != 1) break;
        success = true;
    } while(false);

    furi_string_free(file_type);
    return success;
}

static bool infrared_test_load_raw_signal(
    FlipperFormat* ff,
    const char* signal_name,
    uint32_t** timings,
    uint32_t* timings_count) {
    FuriString* buf;
    buf = furi_string_alloc();
    bool success = false;

    do {
        bool is_name_found = false;
        for(; !is_name_found && flipper_format_read_string(ff, "name", buf);
            is_name_found = !furi_string_cmp(buf, signal_name))
            ;

        if(!is_name_found) break;
        if(!flipper_format_read_string(ff, "type", buf) || furi_string_cmp_str(buf, "raw")) break;
        if(!flipper_format_get_value_count(ff, "data", timings_count)) break;
        if(!*timings_count) break;

        *timings = malloc(*timings_count * sizeof(uint32_t*));
        if(!flipper_format_read_uint32(ff, "data", *timings, *timings_count)) {
            free(*timings);
            break;
        }
        success = true;
    } while(false);

    furi_string_free(buf);
    return success;
}

static bool infrared_test_read_message(FlipperFormat* ff, InfraredMessage* message) {
    FuriString* buf;
    buf = furi_string_alloc();
    bool success = false;

    do {
        if(!flipper_format_read_string(ff, "protocol", buf)) break;
        message->protocol = infrared_get_protocol_by_name(furi_string_get_cstr(buf));
        if(!infrared_is_protocol_valid(message->protocol)) break;
        if(!flipper_format_read_hex(ff, "address", (uint8_t*)&message->address, sizeof(uint32_t)))
            break;
        if(!flipper_format_read_hex(ff, "command", (uint8_t*)&message->command, sizeof(uint32_t)))
            break;
        if(!flipper_format_read_bool(ff, "repeat", &message->repeat, 1)) break;
        success = true;
    } while(false);

    furi_string_free(buf);
    return success;
}

static bool infrared_test_load_messages(
    FlipperFormat* ff,
    const char* signal_name,
    InfraredMessage** messages,
    uint32_t* messages_count) {
    FuriString* buf;
    buf = furi_string_alloc();
    bool success = false;

    do {
        bool is_name_found = false;
        for(; !is_name_found && flipper_format_read_string(ff, "name", buf);
            is_name_found = !furi_string_cmp(buf, signal_name))
            ;

        if(!is_name_found) break;
        if(!flipper_format_read_string(ff, "type", buf) ||
           furi_string_cmp_str(buf, "parsed_array"))
            break;
        if(!flipper_format_read_uint32(ff, "count", messages_count, 1)) break;
        if(!*messages_count) break;

        *messages = malloc(*messages_count * sizeof(InfraredMessage));
        uint32_t i;
        for(i = 0; i < *messages_count; ++i) {
            if(!infrared_test_read_message(ff, (*messages) + i)) {
                break;
            }
        }
        if(*messages_count != i) {
            free(*messages);
            break;
        }
        success = true;
    } while(false);

    furi_string_free(buf);
    return success;
}

static void infrared_test_compare_message_results(
    const InfraredMessage* message_decoded,
    const InfraredMessage* message_expected) {
    mu_check(message_decoded->protocol == message_expected->protocol);
    mu_check(message_decoded->command == message_expected->command);
    mu_check(message_decoded->address == message_expected->address);
    if((message_expected->protocol == InfraredProtocolSIRC) ||
       (message_expected->protocol == InfraredProtocolSIRC15) ||
       (message_expected->protocol == InfraredProtocolSIRC20)) {
        mu_check(message_decoded->repeat == false);
    } else {
        mu_check(message_decoded->repeat == message_expected->repeat);
    }
}

/* Encodes signal and merges same levels (high+high, low+low) */
static void infrared_test_run_encoder_fill_array(
    InfraredEncoderHandler* handler,
    uint32_t* timings,
    uint32_t* timings_len,
    bool* start_level) {
    uint32_t duration = 0;
    bool level = false;
    bool level_read;
    InfraredStatus status = InfraredStatusError;
    size_t i = 0;
    bool first = true;

    while(1) {
        status = infrared_encode(handler, &duration, &level_read);
        if(first) {
            if(start_level) *start_level = level_read;
            first = false;
            timings[0] = 0;
        } else if(level_read != level) {
            ++i;
            furi_check(i < *timings_len);
            timings[i] = 0;
        }
        level = level_read;
        timings[i] += duration;

        furi_check((status == InfraredStatusOk) || (status == InfraredStatusDone));
        if(status == InfraredStatusDone) break;
    }

    *timings_len = i + 1;
}

// messages in input array for encoder should have one protocol
static void infrared_test_run_encoder(InfraredProtocol protocol, uint32_t test_index) {
    uint32_t* timings;
    uint32_t timings_count = 200;
    uint32_t* expected_timings;
    uint32_t expected_timings_count;
    InfraredMessage* input_messages;
    uint32_t input_messages_count;

    FuriString* buf;
    buf = furi_string_alloc();

    const char* protocol_name = infrared_get_protocol_name(protocol);
    mu_assert(infrared_test_prepare_file(protocol_name), "Failed to prepare test file");

    furi_string_printf(buf, "encoder_input%ld", test_index);
    mu_assert(
        infrared_test_load_messages(
            test->ff, furi_string_get_cstr(buf), &input_messages, &input_messages_count),
        "Failed to load messages from file");

    furi_string_printf(buf, "encoder_expected%ld", test_index);
    mu_assert(
        infrared_test_load_raw_signal(
            test->ff, furi_string_get_cstr(buf), &expected_timings, &expected_timings_count),
        "Failed to load raw signal from file");

    flipper_format_buffered_file_close(test->ff);
    furi_string_free(buf);

    uint32_t j = 0;
    timings = malloc(sizeof(uint32_t) * timings_count);

    for(uint32_t message_counter = 0; message_counter < input_messages_count; ++message_counter) {
        const InfraredMessage* message = &input_messages[message_counter];
        if(!message->repeat) {
            infrared_reset_encoder(test->encoder_handler, message);
        }

        timings_count = 200;
        infrared_test_run_encoder_fill_array(test->encoder_handler, timings, &timings_count, NULL);
        furi_check(timings_count <= 200);

        for(size_t i = 0; i < timings_count; ++i, ++j) {
            mu_check(MATCH_TIMING(timings[i], expected_timings[j], 120));
            mu_assert(j < expected_timings_count, "encoded more timings than expected");
        }
    }

    free(input_messages);
    free(expected_timings);
    free(timings);

    mu_assert(j == expected_timings_count, "encoded less timings than expected");
}

static void infrared_test_run_encoder_decoder(InfraredProtocol protocol, uint32_t test_index) {
    uint32_t* timings = 0;
    uint32_t timings_count = 200;
    InfraredMessage* input_messages;
    uint32_t input_messages_count;
    bool level = false;

    FuriString* buf;
    buf = furi_string_alloc();

    timings = malloc(sizeof(uint32_t) * timings_count);

    const char* protocol_name = infrared_get_protocol_name(protocol);
    mu_assert(infrared_test_prepare_file(protocol_name), "Failed to prepare test file");

    furi_string_printf(buf, "encoder_decoder_input%ld", test_index);
    mu_assert(
        infrared_test_load_messages(
            test->ff, furi_string_get_cstr(buf), &input_messages, &input_messages_count),
        "Failed to load messages from file");

    flipper_format_buffered_file_close(test->ff);
    furi_string_free(buf);

    for(uint32_t message_counter = 0; message_counter < input_messages_count; ++message_counter) {
        const InfraredMessage* message_encoded = &input_messages[message_counter];
        if(!message_encoded->repeat) {
            infrared_reset_encoder(test->encoder_handler, message_encoded);
        }

        timings_count = 200;
        infrared_test_run_encoder_fill_array(
            test->encoder_handler, timings, &timings_count, &level);
        furi_check(timings_count <= 200);

        const InfraredMessage* message_decoded = 0;
        for(size_t i = 0; i < timings_count; ++i) {
            message_decoded = infrared_decode(test->decoder_handler, level, timings[i]);
            if((i == timings_count - 2) && level && message_decoded) {
                /* In case we end with space timing - message can be decoded at last mark */
                break;
            } else if(i < timings_count - 1) {
                mu_check(!message_decoded);
            } else {
                if(!message_decoded) {
                    message_decoded = infrared_check_decoder_ready(test->decoder_handler);
                }
                mu_check(message_decoded);
            }
            level = !level;
        }
        if(message_decoded) {
            infrared_test_compare_message_results(message_decoded, message_encoded);
        } else {
            mu_check(0);
        }
    }
    free(input_messages);
    free(timings);
}

static void infrared_test_run_decoder(InfraredProtocol protocol, uint32_t test_index) {
    uint32_t* timings;
    uint32_t timings_count;
    InfraredMessage* messages;
    uint32_t messages_count;

    FuriString* buf;
    buf = furi_string_alloc();

    mu_assert(
        infrared_test_prepare_file(infrared_get_protocol_name(protocol)),
        "Failed to prepare test file");

    furi_string_printf(buf, "decoder_input%ld", test_index);
    mu_assert(
        infrared_test_load_raw_signal(
            test->ff, furi_string_get_cstr(buf), &timings, &timings_count),
        "Failed to load raw signal from file");

    furi_string_printf(buf, "decoder_expected%ld", test_index);
    mu_assert(
        infrared_test_load_messages(
            test->ff, furi_string_get_cstr(buf), &messages, &messages_count),
        "Failed to load messages from file");

    flipper_format_buffered_file_close(test->ff);
    furi_string_free(buf);

    InfraredMessage message_decoded_check_local;
    bool level = 0;
    uint32_t message_counter = 0;
    const InfraredMessage* message_decoded = 0;

    for(uint32_t i = 0; i < timings_count; ++i) {
        const InfraredMessage* message_decoded_check = 0;

        if(timings[i] > INFRARED_RAW_RX_TIMING_DELAY_US) {
            message_decoded_check = infrared_check_decoder_ready(test->decoder_handler);
            if(message_decoded_check) {
                /* infrared_decode() can reset message, but we have to call infrared_decode() to perform real
                 * simulation: infrared_check() by timeout, then infrared_decode() when meet edge */
                message_decoded_check_local = *message_decoded_check;
                message_decoded_check = &message_decoded_check_local;
            }
        }

        message_decoded = infrared_decode(test->decoder_handler, level, timings[i]);

        if(message_decoded_check || message_decoded) {
            mu_assert(
                !(message_decoded_check && message_decoded),
                "both messages decoded: check_ready() and infrared_decode()");

            if(message_decoded_check) {
                message_decoded = message_decoded_check;
            }

            mu_assert(message_counter < messages_count, "decoded more than expected");
            infrared_test_compare_message_results(message_decoded, &messages[message_counter]);

            ++message_counter;
        }
        level = !level;
    }

    message_decoded = infrared_check_decoder_ready(test->decoder_handler);
    if(message_decoded) {
        infrared_test_compare_message_results(message_decoded, &messages[message_counter]);
        ++message_counter;
    }

    free(timings);
    free(messages);

    mu_assert(message_counter == messages_count, "decoded less than expected");
}

MU_TEST(infrared_test_decoder_samsung32) {
    infrared_test_run_decoder(InfraredProtocolSamsung32, 1);
}

MU_TEST(infrared_test_decoder_mixed) {
    infrared_test_run_decoder(InfraredProtocolRC5, 2);
    infrared_test_run_decoder(InfraredProtocolSIRC, 1);
    infrared_test_run_decoder(InfraredProtocolNECext, 1);
    infrared_test_run_decoder(InfraredProtocolRC6, 2);
    infrared_test_run_decoder(InfraredProtocolSamsung32, 1);
    infrared_test_run_decoder(InfraredProtocolRC6, 1);
    infrared_test_run_decoder(InfraredProtocolSamsung32, 1);
    infrared_test_run_decoder(InfraredProtocolRC5, 1);
    infrared_test_run_decoder(InfraredProtocolSIRC, 2);
    infrared_test_run_decoder(InfraredProtocolNECext, 1);
    infrared_test_run_decoder(InfraredProtocolSIRC, 4);
    infrared_test_run_decoder(InfraredProtocolNEC, 2);
    infrared_test_run_decoder(InfraredProtocolRC6, 1);
    infrared_test_run_decoder(InfraredProtocolNECext, 1);
    infrared_test_run_decoder(InfraredProtocolSIRC, 5);
    infrared_test_run_decoder(InfraredProtocolNEC, 3);
    infrared_test_run_decoder(InfraredProtocolRC5, 5);
    infrared_test_run_decoder(InfraredProtocolSamsung32, 1);
    infrared_test_run_decoder(InfraredProtocolSIRC, 3);
    infrared_test_run_decoder(InfraredProtocolKaseikyo, 1);
    infrared_test_run_decoder(InfraredProtocolRCA, 1);
    infrared_test_run_decoder(InfraredProtocolPioneer, 6);
}

MU_TEST(infrared_test_decoder_nec) {
    for(uint32_t i = 1; i <= 3; ++i) {
        infrared_test_run_decoder(InfraredProtocolNEC, i);
    }
}

MU_TEST(infrared_test_decoder_unexpected_end_in_sequence) {
    for(uint32_t i = 1; i <= 2; ++i) {
        infrared_test_run_decoder(InfraredProtocolNEC, i);
        infrared_test_run_decoder(InfraredProtocolNEC, i);
    }
}

MU_TEST(infrared_test_decoder_necext1) {
    for(uint32_t i = 0; i < 2; ++i) {
        UNUSED(i);
        infrared_test_run_decoder(InfraredProtocolNECext, 1);
    }
}

MU_TEST(infrared_test_decoder_long_packets_with_nec_start) {
    for(uint32_t i = 1; i <= 2; ++i) {
        infrared_test_run_decoder(InfraredProtocolNEC42ext, i);
    }
}

MU_TEST(infrared_test_encoder_sirc) {
    for(uint32_t i = 1; i <= 2; ++i) {
        infrared_test_run_encoder(InfraredProtocolSIRC, i);
    }
}

MU_TEST(infrared_test_decoder_sirc) {
    for(uint32_t i = 1; i <= 5; ++i) {
        infrared_test_run_decoder(InfraredProtocolSIRC, 5);
    }
}

MU_TEST(infrared_test_decoder_rc5) {
    infrared_test_run_decoder(InfraredProtocolRC5X, 1);

    for(uint32_t i = 1; i <= 7; ++i) {
        infrared_test_run_decoder(InfraredProtocolRC5, i);
    }
}

MU_TEST(infrared_test_encoder_rc5x) {
    infrared_test_run_encoder(InfraredProtocolRC5X, 1);
}

MU_TEST(infrared_test_encoder_rc5) {
    infrared_test_run_encoder(InfraredProtocolRC5, 1);
}

MU_TEST(infrared_test_decoder_rc6) {
    infrared_test_run_decoder(InfraredProtocolRC6, 1);
}

MU_TEST(infrared_test_encoder_rc6) {
    infrared_test_run_encoder(InfraredProtocolRC6, 1);
}

MU_TEST(infrared_test_decoder_kaseikyo) {
    for(uint32_t i = 1; i <= 6; ++i) {
        infrared_test_run_decoder(InfraredProtocolKaseikyo, i);
    }
}

MU_TEST(infrared_test_decoder_rca) {
    for(uint32_t i = 1; i <= 6; ++i) {
        infrared_test_run_decoder(InfraredProtocolRCA, i);
    }
}

MU_TEST(infrared_test_decoder_pioneer) {
    for(uint32_t i = 1; i <= 11; ++i) {
        infrared_test_run_decoder(InfraredProtocolPioneer, i);
    }
}

MU_TEST(infrared_test_encoder_decoder_all) {
    infrared_test_run_encoder_decoder(InfraredProtocolNEC, 1);
    infrared_test_run_encoder_decoder(InfraredProtocolNECext, 1);
    infrared_test_run_encoder_decoder(InfraredProtocolNEC42, 1);
    infrared_test_run_encoder_decoder(InfraredProtocolNEC42ext, 1);
    infrared_test_run_encoder_decoder(InfraredProtocolSamsung32, 1);
    infrared_test_run_encoder_decoder(InfraredProtocolRC6, 1);
    infrared_test_run_encoder_decoder(InfraredProtocolRC5, 1);
    infrared_test_run_encoder_decoder(InfraredProtocolSIRC, 1);
    infrared_test_run_encoder_decoder(InfraredProtocolKaseikyo, 1);
    infrared_test_run_encoder_decoder(InfraredProtocolRCA, 1);
    infrared_test_run_encoder_decoder(InfraredProtocolPioneer, 1);
}

MU_TEST(infrared_test_ac_database) {
    infrared_brute_force_set_db_filename(test->brutedb, EXT_PATH("infrared/assets/ac.ir"));
    uint32_t i = 0;
    infrared_brute_force_add_record(test->brutedb, i++, "Off");
    infrared_brute_force_add_record(test->brutedb, i++, "Dh");
    infrared_brute_force_add_record(test->brutedb, i++, "Cool_hi");
    infrared_brute_force_add_record(test->brutedb, i++, "Heat_hi");
    infrared_brute_force_add_record(test->brutedb, i++, "Cool_lo");
    infrared_brute_force_add_record(test->brutedb, i++, "Heat_lo");

    mu_assert(
        infrared_brute_force_calculate_messages(test->brutedb) == InfraredErrorCodeNone,
        "universal ac database is invalid");

    infrared_brute_force_reset(test->brutedb);
}

MU_TEST(infrared_test_audio_database) {
    infrared_brute_force_set_db_filename(test->brutedb, EXT_PATH("infrared/assets/audio.ir"));
    uint32_t i = 0;
    infrared_brute_force_add_record(test->brutedb, i++, "Power");
    infrared_brute_force_add_record(test->brutedb, i++, "Mute");
    infrared_brute_force_add_record(test->brutedb, i++, "Play");
    infrared_brute_force_add_record(test->brutedb, i++, "Pause");
    infrared_brute_force_add_record(test->brutedb, i++, "Prev");
    infrared_brute_force_add_record(test->brutedb, i++, "Next");
    infrared_brute_force_add_record(test->brutedb, i++, "Vol_dn");
    infrared_brute_force_add_record(test->brutedb, i++, "Vol_up");

    mu_assert(
        infrared_brute_force_calculate_messages(test->brutedb) == InfraredErrorCodeNone,
        "universal audio database is invalid");

    infrared_brute_force_reset(test->brutedb);
}

MU_TEST(infrared_test_projector_database) {
    infrared_brute_force_set_db_filename(test->brutedb, EXT_PATH("infrared/assets/projectors.ir"));
    uint32_t i = 0;
    infrared_brute_force_add_record(test->brutedb, i++, "Power");
    infrared_brute_force_add_record(test->brutedb, i++, "Mute");
    infrared_brute_force_add_record(test->brutedb, i++, "Vol_up");
    infrared_brute_force_add_record(test->brutedb, i++, "Vol_dn");
    infrared_brute_force_add_record(test->brutedb, i++, "Play");
    infrared_brute_force_add_record(test->brutedb, i++, "Pause");

    mu_assert(
        infrared_brute_force_calculate_messages(test->brutedb) == InfraredErrorCodeNone,
        "universal projector database is invalid");

    infrared_brute_force_reset(test->brutedb);
}

MU_TEST(infrared_test_tv_database) {
    infrared_brute_force_set_db_filename(test->brutedb, EXT_PATH("infrared/assets/tv.ir"));
    uint32_t i = 0;
    infrared_brute_force_add_record(test->brutedb, i++, "Power");
    infrared_brute_force_add_record(test->brutedb, i++, "Mute");
    infrared_brute_force_add_record(test->brutedb, i++, "Vol_up");
    infrared_brute_force_add_record(test->brutedb, i++, "Ch_next");
    infrared_brute_force_add_record(test->brutedb, i++, "Vol_dn");
    infrared_brute_force_add_record(test->brutedb, i++, "Ch_prev");

    mu_assert(
        infrared_brute_force_calculate_messages(test->brutedb) == InfraredErrorCodeNone,
        "universal tv database is invalid");

    infrared_brute_force_reset(test->brutedb);
}

static bool infrared_test_write_tmp_file(const char* content, size_t len) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    storage_simply_mkdir(storage, EXT_PATH(".tmp"));
    storage_simply_mkdir(storage, EXT_PATH(".tmp/unit_tests"));
    storage_simply_mkdir(storage, IR_BF_TEST_TMP_DIR);

    File* file = storage_file_alloc(storage);
    bool ok = false;
    if(storage_file_open(file, IR_BF_TEST_TMP_FILEPATH, FSAM_WRITE, FSOM_CREATE_ALWAYS)) {
        ok = (storage_file_write(file, content, len) == len);
        storage_file_close(file);
    }
    storage_file_free(file);
    furi_record_close(RECORD_STORAGE);
    return ok;
}

static void infrared_test_remove_tmp_file(void) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    storage_simply_remove(storage, IR_BF_TEST_TMP_FILEPATH);
    furi_record_close(RECORD_STORAGE);
}

static InfraredErrorCode infrared_test_validate_tmp_library(const char* content) {
    if(!infrared_test_write_tmp_file(content, strlen(content))) {
        return InfraredErrorCodeFileOperationFailed;
    }

    infrared_brute_force_set_db_filename(test->brutedb, IR_BF_TEST_TMP_FILEPATH);
    infrared_brute_force_add_record(test->brutedb, 0, "Power");
    infrared_brute_force_add_record(test->brutedb, 1, "Mute");

    InfraredErrorCode error = infrared_brute_force_calculate_messages(test->brutedb);
    infrared_brute_force_reset(test->brutedb);
    infrared_test_remove_tmp_file();
    return error;
}

MU_TEST(infrared_test_brute_force_valid_mixed_library) {
    static const char mixed_lib[] = "Filetype: IR library file\n"
                                    "Version: 1\n"
                                    "#\n"
                                    "name: Power\n"
                                    "type: parsed\n"
                                    "protocol: NEC\n"
                                    "address: 04 00 00 00\n"
                                    "command: 08 00 00 00\n"
                                    "#\n"
                                    "name: Power\n"
                                    "type: raw\n"
                                    "frequency: 38000\n"
                                    "duty_cycle: 0.330000\n"
                                    "data:   9000\t4500 560 560  \n"
                                    "#\n"
                                    "name: Mute\n"
                                    "type: raw\n"
                                    "frequency: 38000\n"
                                    "duty_cycle: 0.330000\n"
                                    "data: 0 560 1690\n";

    mu_assert(
        infrared_test_write_tmp_file(mixed_lib, sizeof(mixed_lib) - 1),
        "failed to write mixed library");

    infrared_brute_force_set_db_filename(test->brutedb, IR_BF_TEST_TMP_FILEPATH);
    infrared_brute_force_add_record(test->brutedb, 0, "Power");
    infrared_brute_force_add_record(test->brutedb, 1, "Mute");

    mu_assert(
        infrared_brute_force_calculate_messages(test->brutedb) == InfraredErrorCodeNone,
        "valid mixed library should pass");

    uint32_t count = 0;
    mu_assert(infrared_brute_force_start(test->brutedb, 0, &count), "start Power failed");
    mu_assert_int_eq(2, count);

    InfraredSignal* signal = infrared_signal_alloc();
    mu_assert(infrared_brute_force_load_signal(test->brutedb, 0, signal), "load parsed failed");
    mu_assert(!infrared_signal_is_raw(signal), "first Power signal should be parsed");
    mu_assert(infrared_brute_force_load_signal(test->brutedb, 1, signal), "load raw failed");
    mu_assert(infrared_signal_is_raw(signal), "second Power signal should be raw");
    mu_assert_int_eq(4, infrared_signal_get_raw_signal(signal)->timings_size);
    infrared_signal_free(signal);

    infrared_brute_force_stop(test->brutedb);
    infrared_brute_force_reset(test->brutedb);
    infrared_test_remove_tmp_file();
}

MU_TEST(infrared_test_brute_force_empty_library) {
    static const char empty_lib[] = "Filetype: IR library file\nVersion: 1\n";
    mu_assert(
        infrared_test_validate_tmp_library(empty_lib) == InfraredErrorCodeNone,
        "empty library should return InfraredErrorCodeNone");
}

MU_TEST(infrared_test_brute_force_raw_missing_or_empty_data) {
    static const char missing_data[] = "Filetype: IR library file\n"
                                       "Version: 1\n"
                                       "name: Power\n"
                                       "type: raw\n"
                                       "frequency: 38000\n"
                                       "duty_cycle: 0.330000\n";
    mu_assert(
        infrared_test_validate_tmp_library(missing_data) ==
            InfraredErrorCodeSignalRawUnableToReadTimingsSize,
        "missing data key should fail with UnableToReadTimingsSize");

    static const char empty_data[] = "Filetype: IR library file\n"
                                     "Version: 1\n"
                                     "name: Power\n"
                                     "type: raw\n"
                                     "frequency: 38000\n"
                                     "duty_cycle: 0.330000\n"
                                     "data: \n";
    mu_assert(
        infrared_test_validate_tmp_library(empty_data) ==
            InfraredErrorCodeSignalRawUnableToReadTimingsSize,
        "empty data line should fail with UnableToReadTimingsSize");

    static const char whitespace_data[] = "Filetype: IR library file\n"
                                          "Version: 1\n"
                                          "name: Power\n"
                                          "type: raw\n"
                                          "frequency: 38000\n"
                                          "duty_cycle: 0.330000\n"
                                          "data:    \t  \n";
    mu_assert(
        infrared_test_validate_tmp_library(whitespace_data) ==
            InfraredErrorCodeSignalRawUnableToReadTimingsSize,
        "whitespace-only data line should fail with UnableToReadTimingsSize");
}

MU_TEST(infrared_test_brute_force_raw_invalid_tokens) {
    static const char alpha_token[] = "Filetype: IR library file\n"
                                      "Version: 1\n"
                                      "name: Power\n"
                                      "type: raw\n"
                                      "frequency: 38000\n"
                                      "duty_cycle: 0.330000\n"
                                      "data: 9000 abc 560\n";
    mu_assert(
        infrared_test_validate_tmp_library(alpha_token) ==
            InfraredErrorCodeSignalRawUnableToReadData,
        "non-numeric token should fail with UnableToReadData");

    static const char negative_token[] = "Filetype: IR library file\n"
                                         "Version: 1\n"
                                         "name: Power\n"
                                         "type: raw\n"
                                         "frequency: 38000\n"
                                         "duty_cycle: 0.330000\n"
                                         "data: 9000 -5 560\n";
    mu_assert(
        infrared_test_validate_tmp_library(negative_token) ==
            InfraredErrorCodeSignalRawUnableToReadData,
        "negative token should fail with UnableToReadData");

    static const char overflow_token[] = "Filetype: IR library file\n"
                                         "Version: 1\n"
                                         "name: Power\n"
                                         "type: raw\n"
                                         "frequency: 38000\n"
                                         "duty_cycle: 0.330000\n"
                                         "data: 9000 4294967296 560\n";
    mu_assert(
        infrared_test_validate_tmp_library(overflow_token) ==
            InfraredErrorCodeSignalRawUnableToReadData,
        "overflow uint32 token should fail with UnableToReadData");

    static const char trailing_junk[] = "Filetype: IR library file\n"
                                        "Version: 1\n"
                                        "name: Power\n"
                                        "type: raw\n"
                                        "frequency: 38000\n"
                                        "duty_cycle: 0.330000\n"
                                        "data: 9000 560xyz 560\n";
    mu_assert(
        infrared_test_validate_tmp_library(trailing_junk) ==
            InfraredErrorCodeSignalRawUnableToReadData,
        "token with trailing non-digits should fail with UnableToReadData");
}

MU_TEST(infrared_test_brute_force_raw_oversized_data) {
    FuriString* content = furi_string_alloc_set("Filetype: IR library file\n"
                                                "Version: 1\n"
                                                "name: Power\n"
                                                "type: raw\n"
                                                "frequency: 38000\n"
                                                "duty_cycle: 0.330000\n"
                                                "data:");

    for(size_t i = 0; i < MAX_TIMINGS_AMOUNT; i++) {
        furi_string_cat(content, " 500");
    }
    furi_string_cat(content, "\n");
    mu_assert(
        infrared_test_validate_tmp_library(furi_string_get_cstr(content)) == InfraredErrorCodeNone,
        "exactly MAX_TIMINGS_AMOUNT tokens should pass");

    // Append one more token to exceed MAX_TIMINGS_AMOUNT
    furi_string_trim(content, "\n");
    furi_string_cat(content, " 500\n");
    mu_assert(
        infrared_test_validate_tmp_library(furi_string_get_cstr(content)) ==
            InfraredErrorCodeSignalRawUnableToReadTooLongData,
        "MAX_TIMINGS_AMOUNT + 1 tokens should fail with UnableToReadTooLongData");

    // Invalid token plus > MAX_TIMINGS_AMOUNT total tokens must still return TooLongData
    furi_string_set(
        content,
        "Filetype: IR library file\n"
        "Version: 1\n"
        "name: Power\n"
        "type: raw\n"
        "frequency: 38000\n"
        "duty_cycle: 0.330000\n"
        "data: badtoken");
    for(size_t i = 0; i < MAX_TIMINGS_AMOUNT; i++) {
        furi_string_cat(content, " 500");
    }
    furi_string_cat(content, "\n");
    mu_assert(
        infrared_test_validate_tmp_library(furi_string_get_cstr(content)) ==
            InfraredErrorCodeSignalRawUnableToReadTooLongData,
        "invalid token with > MAX_TIMINGS_AMOUNT tokens should preserve TooLongData precedence");

    furi_string_free(content);
}

MU_TEST(infrared_test_brute_force_invalid_parsed_signals) {
    static const char unknown_protocol[] = "Filetype: IR library file\n"
                                           "Version: 1\n"
                                           "name: Power\n"
                                           "type: parsed\n"
                                           "protocol: UnknownProto\n"
                                           "address: 04 00 00 00\n"
                                           "command: 08 00 00 00\n";
    mu_assert(
        infrared_test_validate_tmp_library(unknown_protocol) ==
            InfraredErrorCodeSignalMessageIsInvalid,
        "unknown protocol should fail with MessageIsInvalid");

    static const char bad_address[] = "Filetype: IR library file\n"
                                      "Version: 1\n"
                                      "name: Power\n"
                                      "type: parsed\n"
                                      "protocol: NEC\n"
                                      "address: FF FF FF FF\n"
                                      "command: 08 00 00 00\n";
    mu_assert(
        infrared_test_validate_tmp_library(bad_address) == InfraredErrorCodeSignalMessageIsInvalid,
        "out-of-range address should fail with MessageIsInvalid");

    static const char bad_command[] = "Filetype: IR library file\n"
                                      "Version: 1\n"
                                      "name: Power\n"
                                      "type: parsed\n"
                                      "protocol: NEC\n"
                                      "address: 04 00 00 00\n"
                                      "command: FF FF FF FF\n";
    mu_assert(
        infrared_test_validate_tmp_library(bad_command) == InfraredErrorCodeSignalMessageIsInvalid,
        "out-of-range command should fail with MessageIsInvalid");

    static const char unknown_type[] = "Filetype: IR library file\n"
                                       "Version: 1\n"
                                       "name: Power\n"
                                       "type: bogus\n";
    mu_assert(
        infrared_test_validate_tmp_library(unknown_type) == InfraredErrorCodeSignalTypeUnknown,
        "unknown signal type should fail with SignalTypeUnknown");
}

MU_TEST(infrared_test_brute_force_button_name_lookup) {
    /* Out-of-range lookups on empty database */
    mu_assert_int_eq(0, infrared_brute_force_get_button_count(test->brutedb));
    mu_assert(
        infrared_brute_force_get_button_name(test->brutedb, 0) == NULL,
        "empty database should return NULL");
    mu_assert(
        infrared_brute_force_get_button_name(test->brutedb, 42) == NULL,
        "empty database out-of-range index should return NULL");

    /* Sequential auto-detected buttons from a multi-button library */
    FuriString* content = furi_string_alloc_set("Filetype: IR library file\nVersion: 1\n");
    const size_t button_count = 24;
    for(size_t b = 0; b < button_count; ++b) {
        for(size_t r = 0; r < 2; ++r) {
            furi_string_cat_printf(
                content,
                "#\n"
                "name: Btn_%02zu\n"
                "type: parsed\n"
                "protocol: NEC\n"
                "address: %02X 00 00 00\n"
                "command: %02X 00 00 00\n",
                b,
                (unsigned)(b & 0xFF),
                (unsigned)(r & 0xFF));
        }
    }

    mu_assert(
        infrared_test_write_tmp_file(furi_string_get_cstr(content), furi_string_size(content)),
        "failed to write multi-button library");
    furi_string_free(content);

    infrared_brute_force_set_db_filename(test->brutedb, IR_BF_TEST_TMP_FILEPATH);
    mu_assert(
        infrared_brute_force_calculate_messages_ex(test->brutedb, true, false) ==
            InfraredErrorCodeNone,
        "auto-detect multi-button library should succeed");
    mu_assert_int_eq(button_count, infrared_brute_force_get_button_count(test->brutedb));

    FuriString* expected = furi_string_alloc();
    for(size_t i = 0; i < button_count; ++i) {
        furi_string_printf(expected, "Btn_%02zu", i);
        const char* actual = infrared_brute_force_get_button_name(test->brutedb, i);
        mu_assert(actual != NULL, "sequential button name should not be NULL");
        mu_assert_string_eq(furi_string_get_cstr(expected), actual);
    }
    furi_string_free(expected);
    mu_assert(
        infrared_brute_force_get_button_name(test->brutedb, button_count) == NULL,
        "index == count should return NULL");
    mu_assert(
        infrared_brute_force_get_button_name(test->brutedb, button_count + 100) == NULL,
        "index > count should return NULL");

    infrared_brute_force_reset(test->brutedb);
    infrared_test_remove_tmp_file();

    /* Duplicate-name overwrites (both in-bounds and sparse index moves) */
    infrared_brute_force_add_record(test->brutedb, 0, "Power");
    infrared_brute_force_add_record(test->brutedb, 2, "Vol_up");
    mu_assert_int_eq(2, infrared_brute_force_get_button_count(test->brutedb));
    mu_assert_string_eq("Power", infrared_brute_force_get_button_name(test->brutedb, 0));
    mu_assert(
        infrared_brute_force_get_button_name(test->brutedb, 1) == NULL,
        "unassigned index 1 should return NULL");

    infrared_brute_force_add_record(test->brutedb, 1, "Power");
    mu_assert(
        infrared_brute_force_get_button_name(test->brutedb, 0) == NULL,
        "previous slot 0 should be cleared after duplicate-name overwrite");
    mu_assert_string_eq("Power", infrared_brute_force_get_button_name(test->brutedb, 1));

    infrared_brute_force_add_record(test->brutedb, 10, "Power");
    mu_assert(
        infrared_brute_force_get_button_name(test->brutedb, 1) == NULL,
        "previous slot 1 should be cleared after moving to sparse index");
    mu_assert(
        infrared_brute_force_get_button_name(test->brutedb, 10) == NULL,
        "sparse index >= count should return NULL");

    infrared_brute_force_add_record(test->brutedb, 0, "Input");
    mu_assert_string_eq("Input", infrared_brute_force_get_button_name(test->brutedb, 0));
    mu_assert_string_eq("Vol_up", infrared_brute_force_get_button_name(test->brutedb, 2));
    infrared_brute_force_reset(test->brutedb);

    /* Sparse and out-of-order indices */
    infrared_brute_force_add_record(test->brutedb, 2, "Two");
    infrared_brute_force_add_record(test->brutedb, 0, "Zero");
    infrared_brute_force_add_record(test->brutedb, 1, "One");
    mu_assert_int_eq(3, infrared_brute_force_get_button_count(test->brutedb));
    mu_assert_string_eq("Zero", infrared_brute_force_get_button_name(test->brutedb, 0));
    mu_assert_string_eq("One", infrared_brute_force_get_button_name(test->brutedb, 1));
    mu_assert_string_eq("Two", infrared_brute_force_get_button_name(test->brutedb, 2));
    mu_assert(
        infrared_brute_force_get_button_name(test->brutedb, 3) == NULL,
        "out-of-range sparse index should return NULL");
    infrared_brute_force_reset(test->brutedb);

    infrared_brute_force_add_record(test->brutedb, 0, "First");
    infrared_brute_force_add_record(test->brutedb, 5, "Sparse");
    mu_assert_int_eq(2, infrared_brute_force_get_button_count(test->brutedb));
    mu_assert_string_eq("First", infrared_brute_force_get_button_name(test->brutedb, 0));
    mu_assert(
        infrared_brute_force_get_button_name(test->brutedb, 1) == NULL,
        "gap index 1 should return NULL");
    mu_assert(
        infrared_brute_force_get_button_name(test->brutedb, 5) == NULL,
        "index >= count should return NULL");

    /* Reuse after infrared_brute_force_reset */
    infrared_brute_force_reset(test->brutedb);
    mu_assert_int_eq(0, infrared_brute_force_get_button_count(test->brutedb));
    mu_assert(
        infrared_brute_force_get_button_name(test->brutedb, 0) == NULL,
        "post-reset lookup should return NULL");

    infrared_brute_force_add_record(test->brutedb, 0, "Ch_up");
    infrared_brute_force_add_record(test->brutedb, 1, "Ch_dn");
    mu_assert_int_eq(2, infrared_brute_force_get_button_count(test->brutedb));
    mu_assert_string_eq("Ch_up", infrared_brute_force_get_button_name(test->brutedb, 0));
    mu_assert_string_eq("Ch_dn", infrared_brute_force_get_button_name(test->brutedb, 1));
    mu_assert(
        infrared_brute_force_get_button_name(test->brutedb, 2) == NULL,
        "post-reset out-of-range lookup should return NULL");
    infrared_brute_force_reset(test->brutedb);
}

static void infrared_test_remote_make_parsed(InfraredSignal* sig, uint32_t addr, uint32_t cmd) {
    const InfraredMessage msg = {
        .protocol = InfraredProtocolNEC,
        .address = addr & 0xFF,
        .command = cmd & 0xFF,
        .repeat = false,
    };
    infrared_signal_set_message(sig, &msg);
}

static void infrared_test_remote_make_raw(InfraredSignal* sig, uint32_t base) {
    const uint32_t timings[4] = {base, base + 100, base + 200, base + 300};
    infrared_signal_set_raw_signal(sig, timings, 4, 38000, 0.33f);
}

static void infrared_test_remote_check_parsed(
    const InfraredRemote* remote,
    size_t index,
    const char* expected_name,
    uint32_t expected_addr,
    uint32_t expected_cmd) {
    mu_assert_string_eq(expected_name, infrared_remote_get_signal_name(remote, index));
    InfraredSignal* sig = infrared_signal_alloc();
    mu_assert(
        infrared_remote_load_signal(remote, sig, index) == InfraredErrorCodeNone,
        "load parsed signal failed");
    mu_assert(!infrared_signal_is_raw(sig), "expected parsed signal");
    const InfraredMessage* msg = infrared_signal_get_message(sig);
    mu_assert_int_eq(InfraredProtocolNEC, msg->protocol);
    mu_assert_int_eq(expected_addr, msg->address);
    mu_assert_int_eq(expected_cmd, msg->command);
    infrared_signal_free(sig);
}

static void infrared_test_remote_check_raw(
    const InfraredRemote* remote,
    size_t index,
    const char* expected_name,
    uint32_t expected_base) {
    mu_assert_string_eq(expected_name, infrared_remote_get_signal_name(remote, index));
    InfraredSignal* sig = infrared_signal_alloc();
    mu_assert(
        infrared_remote_load_signal(remote, sig, index) == InfraredErrorCodeNone,
        "load raw signal failed");
    mu_assert(infrared_signal_is_raw(sig), "expected raw signal");
    const InfraredRawSignal* raw = infrared_signal_get_raw_signal(sig);
    mu_assert_int_eq(4, raw->timings_size);
    mu_assert_int_eq(expected_base, raw->timings[0]);
    infrared_signal_free(sig);
}

MU_TEST(infrared_test_remote_load_and_mutations) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    storage_simply_mkdir(storage, IR_BF_TEST_TMP_DIR);
    furi_record_close(RECORD_STORAGE);

    InfraredRemote* remote = infrared_remote_alloc();
    InfraredSignal* sig = infrared_signal_alloc();

    mu_assert(
        infrared_remote_create(remote, IR_REMOTE_TEST_TMP_PATH) == InfraredErrorCodeNone,
        "create remote failed");

    infrared_test_remote_make_parsed(sig, 0x01, 0x11);
    mu_assert(
        infrared_remote_append_signal(remote, sig, "P0") == InfraredErrorCodeNone,
        "append P0 failed");
    infrared_test_remote_make_raw(sig, 1000);
    mu_assert(
        infrared_remote_append_signal(remote, sig, "R1") == InfraredErrorCodeNone,
        "append R1 failed");
    infrared_test_remote_make_parsed(sig, 0x02, 0x22);
    mu_assert(
        infrared_remote_append_signal(remote, sig, "P2") == InfraredErrorCodeNone,
        "append P2 failed");

    /* Insert at front: [Front, P0, R1, P2] */
    infrared_test_remote_make_raw(sig, 2000);
    mu_assert(
        infrared_remote_insert_signal(remote, sig, "Front", 0) == InfraredErrorCodeNone,
        "insert Front failed");
    mu_assert_int_eq(4, infrared_remote_get_signal_count(remote));
    infrared_test_remote_check_raw(remote, 0, "Front", 2000);
    infrared_test_remote_check_parsed(remote, 1, "P0", 0x01, 0x11);
    infrared_test_remote_check_raw(remote, 2, "R1", 1000);
    infrared_test_remote_check_parsed(remote, 3, "P2", 0x02, 0x22);

    /* Rename index 1 to a longer name */
    mu_assert(
        infrared_remote_rename_signal(remote, 1, "P0_Renamed_Long") == InfraredErrorCodeNone,
        "rename P0 failed");
    infrared_test_remote_check_parsed(remote, 1, "P0_Renamed_Long", 0x01, 0x11);
    infrared_test_remote_check_raw(remote, 2, "R1", 1000);
    infrared_test_remote_check_parsed(remote, 3, "P2", 0x02, 0x22);

    /* Move backward (3 -> 0): [P2, Front, P0_Renamed_Long, R1] */
    mu_assert(
        infrared_remote_move_signal(remote, 3, 0) == InfraredErrorCodeNone, "move 3->0 failed");
    infrared_test_remote_check_parsed(remote, 0, "P2", 0x02, 0x22);
    infrared_test_remote_check_raw(remote, 1, "Front", 2000);
    infrared_test_remote_check_parsed(remote, 2, "P0_Renamed_Long", 0x01, 0x11);
    infrared_test_remote_check_raw(remote, 3, "R1", 1000);

    /* Move forward to last index (0 -> 3): [Front, P0_Renamed_Long, R1, P2] */
    mu_assert(
        infrared_remote_move_signal(remote, 0, 3) == InfraredErrorCodeNone, "move 0->3 failed");
    infrared_test_remote_check_raw(remote, 0, "Front", 2000);
    infrared_test_remote_check_parsed(remote, 1, "P0_Renamed_Long", 0x01, 0x11);
    infrared_test_remote_check_raw(remote, 2, "R1", 1000);
    infrared_test_remote_check_parsed(remote, 3, "P2", 0x02, 0x22);

    /* Delete index 1: [Front, R1, P2] */
    mu_assert(
        infrared_remote_delete_signal(remote, 1) == InfraredErrorCodeNone,
        "delete index 1 failed");
    mu_assert_int_eq(3, infrared_remote_get_signal_count(remote));
    infrared_test_remote_check_raw(remote, 0, "Front", 2000);
    infrared_test_remote_check_raw(remote, 1, "R1", 1000);
    infrared_test_remote_check_parsed(remote, 2, "P2", 0x02, 0x22);

    /* Reload from disk and verify offsets */
    mu_assert(
        infrared_remote_load(remote, IR_REMOTE_TEST_TMP_PATH) == InfraredErrorCodeNone,
        "reload remote failed");
    mu_assert_int_eq(3, infrared_remote_get_signal_count(remote));
    infrared_test_remote_check_raw(remote, 0, "Front", 2000);
    infrared_test_remote_check_raw(remote, 1, "R1", 1000);
    infrared_test_remote_check_parsed(remote, 2, "P2", 0x02, 0x22);

    mu_assert(infrared_remote_remove(remote) == InfraredErrorCodeNone, "remove remote failed");
    mu_assert_int_eq(0, infrared_remote_get_signal_count(remote));

    infrared_signal_free(sig);
    infrared_remote_free(remote);
}

MU_TEST(infrared_test_remote_error_index_and_rollback) {
    static const char corrupt_remote[] = "Filetype: IR signals file\n"
                                         "Version: 1\n"
                                         "# \n"
                                         "name: Good0\n"
                                         "type: parsed\n"
                                         "protocol: NEC\n"
                                         "address: 04 00 00 00\n"
                                         "command: 08 00 00 00\n"
                                         "# \n"
                                         "name: Bad1\n"
                                         "type: bogus\n"
                                         "# \n"
                                         "name: Good2\n"
                                         "type: parsed\n"
                                         "protocol: NEC\n"
                                         "address: 05 00 00 00\n"
                                         "command: 09 00 00 00\n";

    Storage* storage = furi_record_open(RECORD_STORAGE);
    storage_simply_mkdir(storage, IR_BF_TEST_TMP_DIR);
    File* file = storage_file_alloc(storage);
    bool wrote = false;
    if(storage_file_open(file, IR_REMOTE_TEST_CORRUPT_PATH, FSAM_WRITE, FSOM_CREATE_ALWAYS)) {
        wrote =
            (storage_file_write(file, corrupt_remote, sizeof(corrupt_remote) - 1) ==
             sizeof(corrupt_remote) - 1);
        storage_file_close(file);
    }
    storage_file_free(file);
    furi_record_close(RECORD_STORAGE);
    mu_assert(wrote, "failed to write corrupt remote");

    InfraredRemote* remote = infrared_remote_alloc();
    InfraredSignal* sig = infrared_signal_alloc();

    mu_assert(
        infrared_remote_load(remote, IR_REMOTE_TEST_CORRUPT_PATH) == InfraredErrorCodeNone,
        "load corrupt remote failed");
    mu_assert_int_eq(3, infrared_remote_get_signal_count(remote));

    /* Corrupt signal at index 1 must report index 1 */
    InfraredErrorCode err = infrared_remote_load_signal(remote, sig, 1);
    mu_assert_int_eq(InfraredErrorCodeSignalTypeUnknown, INFRARED_ERROR_GET_CODE(err));
    mu_assert_int_eq(1, INFRARED_ERROR_GET_INDEX(err));

    /* Batch rewrite fails when reading Bad1 and must roll back names and offsets */
    err = infrared_remote_move_signal(remote, 2, 0);
    mu_assert(INFRARED_ERROR_PRESENT(err), "move on corrupt remote should fail");
    mu_assert_int_eq(3, infrared_remote_get_signal_count(remote));
    infrared_test_remote_check_parsed(remote, 0, "Good0", 0x04, 0x08);
    infrared_test_remote_check_parsed(remote, 2, "Good2", 0x05, 0x09);

    mu_assert(infrared_remote_remove(remote) == InfraredErrorCodeNone, "remove corrupt failed");
    infrared_signal_free(sig);
    infrared_remote_free(remote);
}

MU_TEST_SUITE(infrared_test) {
    MU_SUITE_CONFIGURE(&infrared_test_alloc, &infrared_test_free);

    MU_RUN_TEST(infrared_test_encoder_sirc);
    MU_RUN_TEST(infrared_test_decoder_sirc);
    MU_RUN_TEST(infrared_test_encoder_rc5x);
    MU_RUN_TEST(infrared_test_encoder_rc5);
    MU_RUN_TEST(infrared_test_decoder_rc5);
    MU_RUN_TEST(infrared_test_decoder_rc6);
    MU_RUN_TEST(infrared_test_encoder_rc6);
    MU_RUN_TEST(infrared_test_decoder_unexpected_end_in_sequence);
    MU_RUN_TEST(infrared_test_decoder_long_packets_with_nec_start);
    MU_RUN_TEST(infrared_test_decoder_nec);
    MU_RUN_TEST(infrared_test_decoder_samsung32);
    MU_RUN_TEST(infrared_test_decoder_necext1);
    MU_RUN_TEST(infrared_test_decoder_kaseikyo);
    MU_RUN_TEST(infrared_test_decoder_rca);
    MU_RUN_TEST(infrared_test_decoder_pioneer);
    MU_RUN_TEST(infrared_test_decoder_mixed);
    MU_RUN_TEST(infrared_test_encoder_decoder_all);
    MU_RUN_TEST(infrared_test_ac_database);
    MU_RUN_TEST(infrared_test_audio_database);
    MU_RUN_TEST(infrared_test_projector_database);
    MU_RUN_TEST(infrared_test_tv_database);
    MU_RUN_TEST(infrared_test_brute_force_valid_mixed_library);
    MU_RUN_TEST(infrared_test_brute_force_empty_library);
    MU_RUN_TEST(infrared_test_brute_force_raw_missing_or_empty_data);
    MU_RUN_TEST(infrared_test_brute_force_raw_invalid_tokens);
    MU_RUN_TEST(infrared_test_brute_force_raw_oversized_data);
    MU_RUN_TEST(infrared_test_brute_force_invalid_parsed_signals);
    MU_RUN_TEST(infrared_test_brute_force_button_name_lookup);
    MU_RUN_TEST(infrared_test_remote_load_and_mutations);
    MU_RUN_TEST(infrared_test_remote_error_index_and_rollback);
}

int run_minunit_test_infrared(void) {
    MU_RUN_SUITE(infrared_test);
    return MU_EXIT_CODE;
}

TEST_API_DEFINE(run_minunit_test_infrared)
