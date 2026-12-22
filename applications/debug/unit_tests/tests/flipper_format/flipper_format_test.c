#include <furi.h>
#include <flipper_format/flipper_format.h>
#include <flipper_format/flipper_format_i.h>
#include <flipper_format/flipper_format_stream.h>
#include <toolbox/stream/stream.h>
#include <toolbox/stream/stream_i.h>
#include "../test.h" // IWYU pragma: keep

#define TEST_DIR_NAME EXT_PATH(".tmp/unit_tests/ff")
#define TEST_DIR      TEST_DIR_NAME "/"

static const char* test_filetype = "Flipper File test";
static const uint32_t test_version = 666;

static const char* test_string_key = "String data";
static const char* test_string_data = "String";
static const char* test_string_updated_data = "New string";

static const char* test_int_key = "Int32 data";
static const int32_t test_int_data[] = {1234, -6345, 7813, 0};
static const int32_t test_int_updated_data[] = {-1337, 69};

static const char* test_uint_key = "Uint32 data";
static const uint32_t test_uint_data[] = {1234, 0, 5678, 9098, 7654321};
static const uint32_t test_uint_updated_data[] = {8, 800, 555, 35, 35};

static const char* test_float_key = "Float data";
static const float test_float_data[] = {1.5f, 1000.0f};
static const float test_float_updated_data[] = {1.2f};

static const char* test_bool_key = "Bool data";
static const bool test_bool_data[] = {true, false};
static const bool test_bool_updated_data[] = {false, true, true};

static const char* test_hex_key = "Hex data";
static const uint8_t test_hex_data[] = {0xDE, 0xAD, 0xBE};
static const uint8_t test_hex_updated_data[] = {0xFE, 0xCA};

#define READ_TEST_NIX "ff_nix.test"
static const char* test_data_nix = "Filetype: Flipper File test\n"
                                   "Version: 666\n"
                                   "# This is comment\n"
                                   "String data: String\n"
                                   "Int32 data: 1234 -6345 7813 0\n"
                                   "Uint32 data: 1234 0 5678 9098 7654321\n"
                                   "Float data: 1.5 1000.0\n"
                                   "Bool data: true false\n"
                                   "Hex data: DE AD BE";

#define READ_TEST_WIN "ff_win.test"
static const char* test_data_win = "Filetype: Flipper File test\r\n"
                                   "Version: 666\r\n"
                                   "# This is comment\r\n"
                                   "String data: String\r\n"
                                   "Int32 data: 1234 -6345 7813 0\r\n"
                                   "Uint32 data: 1234 0 5678 9098 7654321\r\n"
                                   "Float data: 1.5 1000.0\r\n"
                                   "Bool data: true false\r\n"
                                   "Hex data: DE AD BE";

#define READ_TEST_FLP "ff_flp.test"
#define READ_TEST_ODD "ff_oddities.test"
static const char* test_data_odd = "Filetype: Flipper File test\n"
                                   // Tabs before newline
                                   "Version: 666\t\t\n"
                                   "# This is comment\n"
                                   // Windows newline in a UNIX file
                                   "String data: String\r\n"
                                   // Trailing whitespace
                                   "Int32 data: 1234 -6345 7813 0 \n"
                                   // Extra whitespace
                                   "Uint32 data:   1234  0   5678   9098  7654321  \n"
                                   // Mixed whitespace
                                   "Float data: 1.5\t \t1000.0\n"
                                   // Leading tabs after key
                                   "Bool data:\t\ttrue   false\n"
                                   // Mixed trailing whitespace
                                   "Hex data: DE AD BE\t    ";

// data created by user on linux machine
static const char* test_file_linux = TEST_DIR READ_TEST_NIX;
// data created by user on windows machine
static const char* test_file_windows = TEST_DIR READ_TEST_WIN;
// data created by flipper itself
static const char* test_file_flipper = TEST_DIR READ_TEST_FLP;
// data containing odd user input
static const char* test_file_oddities = TEST_DIR READ_TEST_ODD;

static bool storage_write_string(const char* path, const char* data) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    File* file = storage_file_alloc(storage);
    bool result = false;

    do {
        if(!storage_file_open(file, path, FSAM_WRITE, FSOM_CREATE_ALWAYS)) break;
        if(storage_file_write(file, data, strlen(data)) != strlen(data)) break;

        result = true;
    } while(false);

    storage_file_close(file);
    storage_file_free(file);
    furi_record_close(RECORD_STORAGE);

    return result;
}

static void tests_setup(void) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    mu_assert(storage_simply_remove_recursive(storage, TEST_DIR_NAME), "Cannot clean data");
    mu_assert(storage_simply_mkdir(storage, TEST_DIR_NAME), "Cannot create dir");
    furi_record_close(RECORD_STORAGE);
}

static void tests_teardown(void) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    mu_assert(storage_simply_remove_recursive(storage, TEST_DIR_NAME), "Cannot clean data");
    furi_record_close(RECORD_STORAGE);
}

static bool test_read(const char* file_name) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    bool result = false;

    FlipperFormat* file = flipper_format_file_alloc(storage);
    FuriString* string_value;
    string_value = furi_string_alloc();
    uint32_t uint32_value;
    void* scratchpad = malloc(512);

    do {
        if(!flipper_format_file_open_existing(file, file_name)) break;

        if(!flipper_format_read_header(file, string_value, &uint32_value)) break;
        if(furi_string_cmp_str(string_value, test_filetype) != 0) break;
        if(uint32_value != test_version) break;

        if(!flipper_format_read_string(file, test_string_key, string_value)) break;
        if(furi_string_cmp_str(string_value, test_string_data) != 0) break;

        if(!flipper_format_get_value_count(file, test_int_key, &uint32_value)) break;
        if(uint32_value != COUNT_OF(test_int_data)) break;
        if(!flipper_format_read_int32(file, test_int_key, scratchpad, uint32_value)) break;
        if(memcmp(scratchpad, test_int_data, sizeof(int32_t) * COUNT_OF(test_int_data)) != 0)
            break;

        if(!flipper_format_get_value_count(file, test_uint_key, &uint32_value)) break;
        if(uint32_value != COUNT_OF(test_uint_data)) break;
        if(!flipper_format_read_uint32(file, test_uint_key, scratchpad, uint32_value)) break;
        if(memcmp(scratchpad, test_uint_data, sizeof(uint32_t) * COUNT_OF(test_uint_data)) != 0)
            break;

        if(!flipper_format_get_value_count(file, test_float_key, &uint32_value)) break;
        if(uint32_value != COUNT_OF(test_float_data)) break;
        if(!flipper_format_read_float(file, test_float_key, scratchpad, uint32_value)) break;
        if(memcmp(scratchpad, test_float_data, sizeof(float) * COUNT_OF(test_float_data)) != 0)
            break;

        if(!flipper_format_get_value_count(file, test_bool_key, &uint32_value)) break;
        if(uint32_value != COUNT_OF(test_bool_data)) break;
        if(!flipper_format_read_bool(file, test_bool_key, scratchpad, uint32_value)) break;
        if(memcmp(scratchpad, test_bool_data, sizeof(bool) * COUNT_OF(test_bool_data)) != 0) break;

        if(!flipper_format_get_value_count(file, test_hex_key, &uint32_value)) break;
        if(uint32_value != COUNT_OF(test_hex_data)) break;
        if(!flipper_format_read_hex(file, test_hex_key, scratchpad, uint32_value)) break;
        if(memcmp(scratchpad, test_hex_data, sizeof(uint8_t) * COUNT_OF(test_hex_data)) != 0)
            break;

        result = true;
    } while(false);

    free(scratchpad);
    furi_string_free(string_value);

    flipper_format_free(file);

    furi_record_close(RECORD_STORAGE);

    return result;
}

static bool test_read_updated(const char* file_name) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    bool result = false;

    FlipperFormat* file = flipper_format_file_alloc(storage);
    FuriString* string_value;
    string_value = furi_string_alloc();
    uint32_t uint32_value;
    void* scratchpad = malloc(512);

    do {
        if(!flipper_format_file_open_existing(file, file_name)) break;

        if(!flipper_format_read_header(file, string_value, &uint32_value)) break;
        if(furi_string_cmp_str(string_value, test_filetype) != 0) break;
        if(uint32_value != test_version) break;

        if(!flipper_format_read_string(file, test_string_key, string_value)) break;
        if(furi_string_cmp_str(string_value, test_string_updated_data) != 0) break;

        if(!flipper_format_get_value_count(file, test_int_key, &uint32_value)) break;
        if(uint32_value != COUNT_OF(test_int_updated_data)) break;
        if(!flipper_format_read_int32(file, test_int_key, scratchpad, uint32_value)) break;
        if(memcmp(
               scratchpad,
               test_int_updated_data,
               sizeof(int32_t) * COUNT_OF(test_int_updated_data)) != 0)
            break;

        if(!flipper_format_get_value_count(file, test_uint_key, &uint32_value)) break;
        if(uint32_value != COUNT_OF(test_uint_updated_data)) break;
        if(!flipper_format_read_uint32(file, test_uint_key, scratchpad, uint32_value)) break;
        if(memcmp(
               scratchpad,
               test_uint_updated_data,
               sizeof(uint32_t) * COUNT_OF(test_uint_updated_data)) != 0)
            break;

        if(!flipper_format_get_value_count(file, test_float_key, &uint32_value)) break;
        if(uint32_value != COUNT_OF(test_float_updated_data)) break;
        if(!flipper_format_read_float(file, test_float_key, scratchpad, uint32_value)) break;
        if(memcmp(
               scratchpad,
               test_float_updated_data,
               sizeof(float) * COUNT_OF(test_float_updated_data)) != 0)
            break;

        if(!flipper_format_get_value_count(file, test_bool_key, &uint32_value)) break;
        if(uint32_value != COUNT_OF(test_bool_updated_data)) break;
        if(!flipper_format_read_bool(file, test_bool_key, scratchpad, uint32_value)) break;
        if(memcmp(
               scratchpad,
               test_bool_updated_data,
               sizeof(bool) * COUNT_OF(test_bool_updated_data)) != 0)
            break;

        if(!flipper_format_get_value_count(file, test_hex_key, &uint32_value)) break;
        if(uint32_value != COUNT_OF(test_hex_updated_data)) break;
        if(!flipper_format_read_hex(file, test_hex_key, scratchpad, uint32_value)) break;
        if(memcmp(
               scratchpad,
               test_hex_updated_data,
               sizeof(uint8_t) * COUNT_OF(test_hex_updated_data)) != 0)
            break;

        result = true;
    } while(false);

    free(scratchpad);
    furi_string_free(string_value);

    flipper_format_free(file);

    furi_record_close(RECORD_STORAGE);

    return result;
}

static bool test_write(const char* file_name) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    bool result = false;
    FlipperFormat* file = flipper_format_file_alloc(storage);

    do {
        if(!flipper_format_file_open_always(file, file_name)) break;
        if(!flipper_format_write_header_cstr(file, test_filetype, test_version)) break;
        if(!flipper_format_write_comment_cstr(file, "This is comment")) break;
        if(!flipper_format_write_empty_line(file)) break;
        if(!flipper_format_write_string_cstr(file, test_string_key, test_string_data)) break;
        if(!flipper_format_write_int32(file, test_int_key, test_int_data, COUNT_OF(test_int_data)))
            break;
        if(!flipper_format_write_uint32(
               file, test_uint_key, test_uint_data, COUNT_OF(test_uint_data)))
            break;
        if(!flipper_format_write_float(
               file, test_float_key, test_float_data, COUNT_OF(test_float_data)))
            break;
        if(!flipper_format_write_bool(
               file, test_bool_key, test_bool_data, COUNT_OF(test_bool_data)))
            break;
        if(!flipper_format_write_hex(file, test_hex_key, test_hex_data, COUNT_OF(test_hex_data)))
            break;
        result = true;
    } while(false);

    flipper_format_free(file);
    furi_record_close(RECORD_STORAGE);

    return result;
}

static bool test_delete_last_key(const char* file_name) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    bool result = false;
    FlipperFormat* file = flipper_format_file_alloc(storage);

    do {
        if(!flipper_format_file_open_existing(file, file_name)) break;
        if(!flipper_format_delete_key(file, test_hex_key)) break;
        result = true;
    } while(false);

    flipper_format_free(file);
    furi_record_close(RECORD_STORAGE);

    return result;
}

static bool storage_read_string_equals(const char* path, const char* expected) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    File* file = storage_file_alloc(storage);
    bool result = false;
    const size_t expected_len = strlen(expected);
    char* buffer = malloc(expected_len + 1);

    do {
        if(!storage_file_open(file, path, FSAM_READ, FSOM_OPEN_EXISTING)) break;
        if(storage_file_size(file) != expected_len) break;
        if(storage_file_read(file, buffer, expected_len) != expected_len) break;
        result = (memcmp(buffer, expected, expected_len) == 0);
    } while(false);

    free(buffer);
    storage_file_close(file);
    storage_file_free(file);
    furi_record_close(RECORD_STORAGE);

    return result;
}

static bool test_append_key_buffered(const char* file_name) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    bool result = false;
    FlipperFormat* file = flipper_format_buffered_file_alloc(storage);

    do {
        if(!flipper_format_buffered_file_open_append(file, file_name)) break;
        if(!flipper_format_write_string_cstr(file, test_string_key, test_string_data)) break;
        if(!flipper_format_buffered_file_close(file)) break;
        result = true;
    } while(false);

    flipper_format_free(file);
    furi_record_close(RECORD_STORAGE);

    return result;
}

static bool test_append_key(const char* file_name) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    bool result = false;
    FlipperFormat* file = flipper_format_file_alloc(storage);

    do {
        if(!flipper_format_file_open_append(file, file_name)) break;
        if(!flipper_format_write_hex(file, test_hex_key, test_hex_data, COUNT_OF(test_hex_data)))
            break;
        result = true;
    } while(false);

    flipper_format_free(file);
    furi_record_close(RECORD_STORAGE);

    return result;
}

static bool test_update(const char* file_name) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    bool result = false;
    FlipperFormat* file = flipper_format_file_alloc(storage);

    do {
        if(!flipper_format_file_open_existing(file, file_name)) break;
        if(!flipper_format_update_string_cstr(file, test_string_key, test_string_updated_data))
            break;
        if(!flipper_format_update_int32(
               file, test_int_key, test_int_updated_data, COUNT_OF(test_int_updated_data)))
            break;
        if(!flipper_format_update_uint32(
               file, test_uint_key, test_uint_updated_data, COUNT_OF(test_uint_updated_data)))
            break;
        if(!flipper_format_update_float(
               file, test_float_key, test_float_updated_data, COUNT_OF(test_float_updated_data)))
            break;
        if(!flipper_format_update_bool(
               file, test_bool_key, test_bool_updated_data, COUNT_OF(test_bool_updated_data)))
            break;
        if(!flipper_format_update_hex(
               file, test_hex_key, test_hex_updated_data, COUNT_OF(test_hex_updated_data)))
            break;

        result = true;
    } while(false);

    flipper_format_free(file);
    furi_record_close(RECORD_STORAGE);

    return result;
}

static bool test_update_backward(const char* file_name) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    bool result = false;
    FlipperFormat* file = flipper_format_file_alloc(storage);

    do {
        if(!flipper_format_file_open_existing(file, file_name)) break;
        if(!flipper_format_update_string_cstr(file, test_string_key, test_string_data)) break;
        if(!flipper_format_update_int32(file, test_int_key, test_int_data, COUNT_OF(test_int_data)))
            break;
        if(!flipper_format_update_uint32(
               file, test_uint_key, test_uint_data, COUNT_OF(test_uint_data)))
            break;
        if(!flipper_format_update_float(
               file, test_float_key, test_float_data, COUNT_OF(test_float_data)))
            break;
        if(!flipper_format_update_bool(
               file, test_bool_key, test_bool_data, COUNT_OF(test_bool_data)))
            break;
        if(!flipper_format_update_hex(file, test_hex_key, test_hex_data, COUNT_OF(test_hex_data)))
            break;

        result = true;
    } while(false);

    flipper_format_free(file);
    furi_record_close(RECORD_STORAGE);

    return result;
}

static bool test_write_multikey(const char* file_name) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    bool result = false;
    FlipperFormat* file = flipper_format_file_alloc(storage);

    do {
        if(!flipper_format_file_open_always(file, file_name)) break;
        if(!flipper_format_write_header_cstr(file, test_filetype, test_version)) break;

        bool error = false;
        for(uint8_t index = 0; index < 100; index++) {
            if(!flipper_format_write_hex(file, test_hex_key, &index, 1)) {
                error = true;
                break;
            }
        }
        if(error) break;

        result = true;
    } while(false);

    flipper_format_free(file);
    furi_record_close(RECORD_STORAGE);

    return result;
}

static bool test_read_multikey(const char* file_name) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    bool result = false;
    FlipperFormat* file = flipper_format_file_alloc(storage);

    FuriString* string_value;
    string_value = furi_string_alloc();
    uint32_t uint32_value;

    do {
        if(!flipper_format_file_open_existing(file, file_name)) break;
        if(!flipper_format_read_header(file, string_value, &uint32_value)) break;
        if(furi_string_cmp_str(string_value, test_filetype) != 0) break;
        if(uint32_value != test_version) break;

        bool error = false;
        uint8_t uint8_value;
        for(uint8_t index = 0; index < 100; index++) {
            if(!flipper_format_read_hex(file, test_hex_key, &uint8_value, 1)) {
                error = true;
                break;
            }

            if(uint8_value != index) {
                error = true;
                break;
            }
        }
        if(error) break;

        result = true;
    } while(false);

    furi_string_free(string_value);

    flipper_format_free(file);
    furi_record_close(RECORD_STORAGE);

    return result;
}

MU_TEST(flipper_format_write_test) {
    mu_assert(storage_write_string(test_file_linux, test_data_nix), "Write test error [Linux]");
    mu_assert(
        storage_write_string(test_file_windows, test_data_win), "Write test error [Windows]");
    mu_assert(test_write(test_file_flipper), "Write test error [Flipper]");
}

MU_TEST(flipper_format_read_test) {
    mu_assert(test_read(test_file_linux), "Read test error [Linux]");
    mu_assert(test_read(test_file_windows), "Read test error [Windows]");
    mu_assert(test_read(test_file_flipper), "Read test error [Flipper]");
}

MU_TEST(flipper_format_delete_test) {
    mu_assert(test_delete_last_key(test_file_linux), "Cannot delete key [Linux]");
    mu_assert(test_delete_last_key(test_file_windows), "Cannot delete key [Windows]");
    mu_assert(test_delete_last_key(test_file_flipper), "Cannot delete key [Flipper]");
}

MU_TEST(flipper_format_delete_result_test) {
    mu_assert(!test_read(test_file_linux), "Key deleted incorrectly [Linux]");
    mu_assert(!test_read(test_file_windows), "Key deleted incorrectly [Windows]");
    mu_assert(!test_read(test_file_flipper), "Key deleted incorrectly [Flipper]");
}

MU_TEST(flipper_format_append_test) {
    mu_assert(test_append_key(test_file_linux), "Cannot append data [Linux]");
    mu_assert(test_append_key(test_file_windows), "Cannot append data [Windows]");
    mu_assert(test_append_key(test_file_flipper), "Cannot append data [Flipper]");
}

MU_TEST(flipper_format_append_result_test) {
    mu_assert(test_read(test_file_linux), "Data appended incorrectly [Linux]");
    mu_assert(test_read(test_file_windows), "Data appended incorrectly [Windows]");
    mu_assert(test_read(test_file_flipper), "Data appended incorrectly [Flipper]");
}

MU_TEST(flipper_format_update_1_test) {
    mu_assert(test_update(test_file_linux), "Cannot update data #1 [Linux]");
    mu_assert(test_update(test_file_windows), "Cannot update data #1 [Windows]");
    mu_assert(test_update(test_file_flipper), "Cannot update data #1 [Flipper]");
}

MU_TEST(flipper_format_update_1_result_test) {
    mu_assert(test_read_updated(test_file_linux), "Data #1 updated incorrectly [Linux]");
    mu_assert(test_read_updated(test_file_windows), "Data #1 updated incorrectly [Windows]");
    mu_assert(test_read_updated(test_file_flipper), "Data #1 updated incorrectly [Flipper]");
}

MU_TEST(flipper_format_update_2_test) {
    mu_assert(test_update_backward(test_file_linux), "Cannot update data #2 [Linux]");
    mu_assert(test_update_backward(test_file_windows), "Cannot update data #2 [Windows]");
    mu_assert(test_update_backward(test_file_flipper), "Cannot update data #2 [Flipper]");
}

MU_TEST(flipper_format_update_2_result_test) {
    mu_assert(test_read(test_file_linux), "Data #2 updated incorrectly [Linux]");
    mu_assert(test_read(test_file_windows), "Data #2 updated incorrectly [Windows]");
    mu_assert(test_read(test_file_flipper), "Data #2 updated incorrectly [Flipper]");
}

MU_TEST(flipper_format_multikey_test) {
    mu_assert(test_write_multikey(TEST_DIR "ff_multiline.test"), "Multikey write test error");
    mu_assert(test_read_multikey(TEST_DIR "ff_multiline.test"), "Multikey read test error");
}

MU_TEST(flipper_format_buffered_append_test) {
    const char* empty_path = TEST_DIR "ff_buf_append_empty.test";
    const char* with_lf_path = TEST_DIR "ff_buf_append_lf.test";
    const char* without_lf_path = TEST_DIR "ff_buf_append_nolf.test";
    const char* missing_dir_path = TEST_DIR "nonexistent_dir/ff_buf_append.test";

    mu_assert(storage_write_string(empty_path, ""), "Write empty file failed");
    mu_assert(test_append_key_buffered(empty_path), "Buffered append failed [Empty]");
    mu_assert(
        storage_read_string_equals(empty_path, "String data: String\n"),
        "Buffered append content mismatch [Empty]");

    mu_assert(
        storage_write_string(with_lf_path, "Filetype: Flipper File test\nVersion: 666\n"),
        "Write trailing LF file failed");
    mu_assert(test_append_key_buffered(with_lf_path), "Buffered append failed [Trailing LF]");
    mu_assert(
        storage_read_string_equals(
            with_lf_path, "Filetype: Flipper File test\nVersion: 666\nString data: String\n"),
        "Buffered append content mismatch [Trailing LF]");

    mu_assert(
        storage_write_string(without_lf_path, "Filetype: Flipper File test\nVersion: 666"),
        "Write no-LF file failed");
    mu_assert(
        test_append_key_buffered(without_lf_path), "Buffered append failed [No trailing LF]");
    mu_assert(
        storage_read_string_equals(
            without_lf_path, "Filetype: Flipper File test\nVersion: 666\nString data: String\n"),
        "Buffered append content mismatch [No trailing LF]");

    mu_assert(
        !test_append_key_buffered(missing_dir_path),
        "Buffered append should fail on nonexistent directory");
}

MU_TEST(flipper_format_oddities_test) {
    mu_assert(
        storage_write_string(test_file_oddities, test_data_odd), "Write test error [Oddities]");
    mu_assert(test_read(test_file_linux), "Read test error [Oddities]");
}

typedef struct {
    Stream base;
    const uint8_t* data;
    size_t size;
    size_t pos;
    size_t read_calls;
    size_t seek_calls;
    size_t backward_seek_calls;
} FlipperFormatMockStream;

static void ff_mock_free(Stream* stream) {
    UNUSED(stream);
}

static bool ff_mock_eof(Stream* stream) {
    FlipperFormatMockStream* ms = (FlipperFormatMockStream*)stream;
    return ms->pos >= ms->size;
}

static void ff_mock_clean(Stream* stream) {
    FlipperFormatMockStream* ms = (FlipperFormatMockStream*)stream;
    ms->pos = 0;
    ms->size = 0;
}

static bool ff_mock_seek(Stream* stream, int32_t offset, StreamOffset offset_type) {
    FlipperFormatMockStream* ms = (FlipperFormatMockStream*)stream;
    ms->seek_calls++;
    if(offset_type == StreamOffsetFromCurrent && offset < 0) {
        ms->backward_seek_calls++;
    }

    int32_t target = 0;
    if(offset_type == StreamOffsetFromStart) {
        target = offset;
    } else if(offset_type == StreamOffsetFromCurrent) {
        target = (int32_t)ms->pos + offset;
    } else if(offset_type == StreamOffsetFromEnd) {
        target = (int32_t)ms->size + offset;
    } else {
        return false;
    }

    if(target < 0 || (size_t)target > ms->size) {
        return false;
    }
    ms->pos = (size_t)target;
    return true;
}

static size_t ff_mock_tell(Stream* stream) {
    FlipperFormatMockStream* ms = (FlipperFormatMockStream*)stream;
    return ms->pos;
}

static size_t ff_mock_size(Stream* stream) {
    FlipperFormatMockStream* ms = (FlipperFormatMockStream*)stream;
    return ms->size;
}

static size_t ff_mock_write(Stream* stream, const uint8_t* data, size_t size) {
    UNUSED(stream);
    UNUSED(data);
    UNUSED(size);
    return 0;
}

static size_t ff_mock_read(Stream* stream, uint8_t* data, size_t count) {
    FlipperFormatMockStream* ms = (FlipperFormatMockStream*)stream;
    ms->read_calls++;
    if(ms->pos >= ms->size) {
        return 0;
    }
    size_t avail = ms->size - ms->pos;
    if(count > avail) {
        count = avail;
    }
    memcpy(data, ms->data + ms->pos, count);
    ms->pos += count;
    return count;
}

static bool ff_mock_delete_and_insert(
    Stream* stream,
    size_t delete_size,
    StreamWriteCB write_cb,
    const void* ctx) {
    UNUSED(stream);
    UNUSED(delete_size);
    UNUSED(write_cb);
    UNUSED(ctx);
    return false;
}

static const StreamVTable ff_mock_vtable = {
    .free = ff_mock_free,
    .eof = ff_mock_eof,
    .clean = ff_mock_clean,
    .seek = ff_mock_seek,
    .tell = ff_mock_tell,
    .size = ff_mock_size,
    .write = ff_mock_write,
    .read = ff_mock_read,
    .delete_and_insert = ff_mock_delete_and_insert,
};

static void ff_mock_init(FlipperFormatMockStream* ms, const char* text) {
    memset(ms, 0, sizeof(*ms));
    ms->base.vtable = &ff_mock_vtable;
    ms->data = (const uint8_t*)text;
    ms->size = strlen(text);
}

MU_TEST(flipper_format_chunk_boundary_test) {
    char* doc = malloc(256);
    mu_assert(doc != NULL, "OOM");

    for(size_t pad = 118; pad <= 134; pad++) {
        size_t pos = 0;
        pos += (size_t)snprintf(doc + pos, 256 - pos, "Data: ");
        for(size_t i = 0; i < pad; i++) {
            doc[pos++] = (i % 3 == 0) ? '\t' : ' ';
        }
        snprintf(doc + pos, 256 - pos, "1234567890 42 987654321\r\nAfter: 77\n");

        FlipperFormatMockStream ms;
        ff_mock_init(&ms, doc);
        Stream* s = &ms.base;

        uint32_t count = 0;
        mu_assert(
            flipper_format_stream_get_value_count(s, "Data", &count, false),
            "Boundary count failed");
        mu_assert_int_eq(3, (int)count);
        mu_assert_int_eq(0, (int)stream_tell(s));

        uint32_t vals[3] = {0};
        mu_assert(
            flipper_format_stream_read_value_line(
                s, "Data", FlipperStreamValueUint32, vals, 3, false),
            "Boundary read failed");
        mu_assert_int_eq(1234567890, (int)vals[0]);
        mu_assert_int_eq(42, (int)vals[1]);
        mu_assert_int_eq(987654321, (int)vals[2]);

        uint32_t after = 0;
        mu_assert(
            flipper_format_stream_read_value_line(
                s, "After", FlipperStreamValueUint32, &after, 1, false),
            "Boundary next key failed");
        mu_assert_int_eq(77, (int)after);
    }

    free(doc);
}

MU_TEST(flipper_format_512_array_io_count_test) {
    const size_t array_len = 512;
    const size_t doc_cap = 4096;
    char* doc = malloc(doc_cap);
    uint32_t* values = malloc(array_len * sizeof(uint32_t));
    mu_assert(doc != NULL && values != NULL, "OOM");

    size_t pos = (size_t)snprintf(doc, doc_cap, "Raw_data: ");
    for(size_t i = 0; i < array_len; i++) {
        uint32_t timing = 500U + ((uint32_t)i * 17U);
        pos += (size_t)snprintf(
            doc + pos, doc_cap - pos, "%s%lu", (i == 0) ? "" : " ", (unsigned long)timing);
    }
    snprintf(doc + pos, doc_cap - pos, "\nNext: 42\n");

    FlipperFormatMockStream ms;
    ff_mock_init(&ms, doc);
    Stream* s = &ms.base;

    uint32_t count = 0;
    mu_assert(
        flipper_format_stream_get_value_count(s, "Raw_data", &count, false),
        "512-element count failed");
    mu_assert_int_eq((int)array_len, (int)count);
    mu_assert_int_eq(0, (int)stream_tell(s));
    mu_assert(ms.read_calls <= 40, "Too many stream_read calls in get_value_count");
    mu_assert(ms.backward_seek_calls <= 1, "Per-token seeking detected in get_value_count");

    ms.read_calls = 0;
    ms.seek_calls = 0;
    ms.backward_seek_calls = 0;

    mu_assert(
        flipper_format_stream_read_value_line(
            s, "Raw_data", FlipperStreamValueUint32, values, array_len, false),
        "512-element read failed");
    mu_assert(ms.read_calls <= 40, "Too many stream_read calls in read_value_line");
    mu_assert(ms.backward_seek_calls <= 2, "Per-token seeking detected in read_value_line");

    for(size_t i = 0; i < array_len; i++) {
        mu_assert_int_eq((int)(500U + ((uint32_t)i * 17U)), (int)values[i]);
    }

    uint32_t next_val = 0;
    mu_assert(
        flipper_format_stream_read_value_line(
            s, "Next", FlipperStreamValueUint32, &next_val, 1, false),
        "Next key after 512-element array failed");
    mu_assert_int_eq(42, (int)next_val);

    free(values);
    free(doc);
}

MU_TEST(flipper_format_edge_cases_test) {
    /* Empty value line + cursor recovery */
    {
        const char* doc = "Empty:   \t\r\nNext: 12\n";
        FlipperFormatMockStream ms;
        ff_mock_init(&ms, doc);
        Stream* s = &ms.base;

        uint32_t count = 99;
        mu_assert(
            !flipper_format_stream_get_value_count(s, "Empty", &count, false),
            "Empty line count should fail");
        mu_assert_int_eq(0, (int)count);
        mu_assert_int_eq(0, (int)stream_tell(s));

        uint32_t val = 0;
        mu_assert(
            !flipper_format_stream_read_value_line(
                s, "Empty", FlipperStreamValueUint32, &val, 1, false),
            "Empty line read should fail");
        mu_assert(
            flipper_format_stream_read_value_line(
                s, "Next", FlipperStreamValueUint32, &val, 1, false),
            "Next key after empty line failed");
        mu_assert_int_eq(12, (int)val);
    }

    /* Malformed token, short array, and EOF without newline */
    {
        const char* doc = "Bad: 10 xyz 30\nShort: 1 2\nTail: 7 8 9";
        FlipperFormatMockStream ms;
        ff_mock_init(&ms, doc);
        Stream* s = &ms.base;

        int32_t vals[3] = {0};
        mu_assert(
            !flipper_format_stream_read_value_line(
                s, "Bad", FlipperStreamValueInt32, vals, 3, false),
            "Malformed int token should fail");
        mu_assert(
            !flipper_format_stream_read_value_line(
                s, "Short", FlipperStreamValueInt32, vals, 3, false),
            "Short array read should fail");

        uint32_t tail_count = 0;
        mu_assert(
            flipper_format_stream_get_value_count(s, "Tail", &tail_count, false),
            "EOF without newline count failed");
        mu_assert_int_eq(3, (int)tail_count);
        mu_assert(
            flipper_format_stream_read_value_line(
                s, "Tail", FlipperStreamValueInt32, vals, 3, false),
            "EOF without newline read failed");
        mu_assert_int_eq(7, (int)vals[0]);
        mu_assert_int_eq(8, (int)vals[1]);
        mu_assert_int_eq(9, (int)vals[2]);
    }
}

MU_TEST_SUITE(flipper_format) {
    tests_setup();
    MU_RUN_TEST(flipper_format_write_test);
    MU_RUN_TEST(flipper_format_read_test);
    MU_RUN_TEST(flipper_format_delete_test);
    MU_RUN_TEST(flipper_format_delete_result_test);
    MU_RUN_TEST(flipper_format_append_test);
    MU_RUN_TEST(flipper_format_append_result_test);
    MU_RUN_TEST(flipper_format_update_1_test);
    MU_RUN_TEST(flipper_format_update_1_result_test);
    MU_RUN_TEST(flipper_format_update_2_test);
    MU_RUN_TEST(flipper_format_update_2_result_test);
    MU_RUN_TEST(flipper_format_multikey_test);
    MU_RUN_TEST(flipper_format_buffered_append_test);
    MU_RUN_TEST(flipper_format_oddities_test);
    MU_RUN_TEST(flipper_format_chunk_boundary_test);
    MU_RUN_TEST(flipper_format_512_array_io_count_test);
    MU_RUN_TEST(flipper_format_edge_cases_test);
    tests_teardown();
}

int run_minunit_test_flipper_format(void) {
    MU_RUN_SUITE(flipper_format);
    return MU_EXIT_CODE;
}

TEST_API_DEFINE(run_minunit_test_flipper_format)
