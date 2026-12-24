/* Host ASan/UBSan regression tests for custom preset validation in
 * lib/subghz/subghz_setting.c.
 *
 * Covers:
 * - Double-free regression when deleting a valid "CUSTOM" preset and then
 *   loading a malformed odd-length preset ("AA") into the reused POD slot.
 * - Rejection of missing key, 0-byte value, odd byte count, invalid hex, and
 *   oversized (> 512 bytes) Custom_preset_data without mutating preset array.
 * - Valid custom preset loading, boundary 512-byte preset loading, and exact
 *   byte/size/name fidelity.
 * - subghz_setting_load() skipping malformed custom presets in setting_user
 *   while continuing to load subsequent valid custom presets.
 * - Clean reset via subghz_setting_load_default() and subghz_setting_free().
 */

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <furi.h>
#include <lib/flipper_format/flipper_format.h>
#include <lib/flipper_format/flipper_format_i.h>
#include <lib/subghz/devices/cc1101_configs.h>
#include <lib/subghz/subghz_setting.h>
#include <storage/storage.h>

/* Minimal CC1101 preset register arrays referenced by subghz_setting_load_default_region().
 * Each ends with 0x00, 0x00 followed by an 8-byte PA table. */
#define STUB_CC1101_PRESET \
    { 0x02, 0x0D, 0x00, 0x00, 0x00, 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }

const uint8_t subghz_device_cc1101_preset_ook_270khz_async_regs[] = STUB_CC1101_PRESET;
const uint8_t subghz_device_cc1101_preset_ook_650khz_async_regs[] = STUB_CC1101_PRESET;
const uint8_t subghz_device_cc1101_preset_2fsk_dev2_38khz_async_regs[] = STUB_CC1101_PRESET;
const uint8_t subghz_device_cc1101_preset_2fsk_dev47_6khz_async_regs[] = STUB_CC1101_PRESET;
const uint8_t subghz_device_cc1101_preset_2fsk_dev12khz_async_regs[] = STUB_CC1101_PRESET;

/* Minimal furi_record_open / furi_record_close and stdio-backed Storage File
 * stubs for subghz_setting_load() / file_stream. */
static int g_storage_stub;

size_t memmgr_heap_get_max_free_block(void) {
    return 65536;
}

void* furi_record_open(const char* name) {
    assert(strcmp(name, RECORD_STORAGE) == 0);
    return &g_storage_stub;
}

void furi_record_close(const char* name) {
    assert(strcmp(name, RECORD_STORAGE) == 0);
}

struct File {
    FILE* fp;
    FS_Error err;
};

File* storage_file_alloc(Storage* storage) {
    (void)storage;
    File* f = calloc(1, sizeof(File));
    assert(f != NULL);
    return f;
}

void storage_file_free(File* file) {
    if(file) {
        if(file->fp) {
            fclose(file->fp);
        }
        free(file);
    }
}

bool storage_file_open(
    File* file,
    const char* path,
    FS_AccessMode access_mode,
    FS_OpenMode open_mode) {
    (void)access_mode;
    (void)open_mode;
    file->fp = fopen(path, "rb");
    file->err = file->fp ? FSE_OK : FSE_NOT_EXIST;
    return file->fp != NULL;
}

bool storage_file_close(File* file) {
    if(file->fp) {
        fclose(file->fp);
        file->fp = NULL;
    }
    file->err = FSE_OK;
    return true;
}

FS_Error storage_file_get_error(File* file) {
    return file->err;
}

bool storage_file_eof(File* file) {
    return !file->fp || feof(file->fp) != 0;
}

bool storage_file_seek(File* file, uint32_t offset, bool from_start) {
    if(!file->fp) return false;
    return fseek(file->fp, (long)offset, from_start ? SEEK_SET : SEEK_CUR) == 0;
}

uint64_t storage_file_tell(File* file) {
    if(!file->fp) return 0;
    long pos = ftell(file->fp);
    return pos >= 0 ? (uint64_t)pos : 0;
}

uint64_t storage_file_size(File* file) {
    if(!file->fp) return 0;
    long cur = ftell(file->fp);
    fseek(file->fp, 0, SEEK_END);
    long end = ftell(file->fp);
    fseek(file->fp, cur, SEEK_SET);
    return end >= 0 ? (uint64_t)end : 0;
}

bool storage_file_truncate(File* file) {
    (void)file;
    return false;
}

size_t storage_file_read(File* file, void* buff, size_t bytes_to_read) {
    if(!file->fp) return 0;
    return fread(buff, 1, bytes_to_read, file->fp);
}

size_t storage_file_write(File* file, const void* buff, size_t bytes_to_write) {
    (void)file;
    (void)buff;
    (void)bytes_to_write;
    return 0;
}

FS_Error storage_common_remove(Storage* storage, const char* path) {
    (void)storage;
    return remove(path) == 0 ? FSE_OK : FSE_NOT_EXIST;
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
    (void)filename;
    (void)fileextension;
    (void)nextfilename;
    (void)max_len;
    return false;
}

static FlipperFormat* make_fff_from_str(const char* content) {
    FlipperFormat* fff = flipper_format_string_alloc();
    assert(fff != NULL);
    Stream* stream = flipper_format_get_raw_stream(fff);
    assert(stream_write_cstring(stream, content) == strlen(content));
    assert(flipper_format_rewind(fff));
    return fff;
}

static void write_text_file(const char* path, const char* content) {
    FILE* f = fopen(path, "wb");
    assert(f != NULL);
    assert(fwrite(content, 1, strlen(content), f) == strlen(content));
    assert(fclose(f) == 0);
}

/* Primary regression test: delete valid "CUSTOM", then fail on malformed "AA".
 * Previously pushed a raw POD slot before validating Custom_preset_data,
 * reusing the freed custom_preset_data pointer and double-freeing on
 * subghz_setting_free(). */
static void test_delete_then_malformed_no_double_free(void) {
    SubGhzSetting* setting = subghz_setting_alloc();
    assert(setting != NULL);

    FlipperFormat* fff_valid =
        make_fff_from_str("Filetype: Flipper SubGhz Key File\n"
                          "Version: 1\n"
                          "Custom_preset_data: 02 0D 08 32 00 00 C0 00 00 00 00 00 00 00\n");
    FlipperFormat* fff_malformed_odd_aa = make_fff_from_str("Filetype: Flipper SubGhz Key File\n"
                                                            "Version: 1\n"
                                                            "Custom_preset_data: AA\n");

    assert(subghz_setting_load_custom_preset(setting, "CUSTOM", fff_valid));
    assert(subghz_setting_get_preset_count(setting) == 1);
    assert(subghz_setting_delete_custom_preset(setting, "CUSTOM"));
    assert(subghz_setting_get_preset_count(setting) == 0);

    bool ok = subghz_setting_load_custom_preset(setting, "CUSTOM", fff_malformed_odd_aa);
    assert(!ok);
    assert(subghz_setting_get_preset_count(setting) == 0);

    flipper_format_free(fff_malformed_odd_aa);
    flipper_format_free(fff_valid);
    subghz_setting_free(setting);
}

/* Verify all malformed inputs fail cleanly without mutating the preset array,
 * including after a prior delete that vacated a POD slot. */
static void test_malformed_inputs_rejected(void) {
    SubGhzSetting* setting = subghz_setting_alloc();
    assert(setting != NULL);

    /* Seed and delete once so the first POD slot has previously held heap memory. */
    FlipperFormat* fff_seed =
        make_fff_from_str("Custom_preset_data: 02 0D 00 00 C0 00 00 00 00 00 00 00\n");
    assert(subghz_setting_load_custom_preset(setting, "CUSTOM", fff_seed));
    assert(subghz_setting_delete_custom_preset(setting, "CUSTOM"));
    assert(subghz_setting_get_preset_count(setting) == 0);
    flipper_format_free(fff_seed);

    /* 1. Missing Custom_preset_data key */
    FlipperFormat* fff_missing = make_fff_from_str("Filetype: Flipper SubGhz Key File\n"
                                                   "Version: 1\n"
                                                   "Preset: FuriHalSubGhzPresetCustom\n");
    assert(!subghz_setting_load_custom_preset(setting, "CUSTOM", fff_missing));
    assert(subghz_setting_get_preset_count(setting) == 0);
    flipper_format_free(fff_missing);

    /* 2. Empty (0 bytes) Custom_preset_data */
    FlipperFormat* fff_empty = make_fff_from_str("Custom_preset_data:\n");
    assert(!subghz_setting_load_custom_preset(setting, "CUSTOM", fff_empty));
    assert(subghz_setting_get_preset_count(setting) == 0);
    flipper_format_free(fff_empty);

    /* 3. Odd byte count (1 byte and 3 bytes) */
    FlipperFormat* fff_odd_1 = make_fff_from_str("Custom_preset_data: AA\n");
    assert(!subghz_setting_load_custom_preset(setting, "CUSTOM", fff_odd_1));
    assert(subghz_setting_get_preset_count(setting) == 0);
    flipper_format_free(fff_odd_1);

    FlipperFormat* fff_odd_3 = make_fff_from_str("Custom_preset_data: 02 0D 00\n");
    assert(!subghz_setting_load_custom_preset(setting, "CUSTOM", fff_odd_3));
    assert(subghz_setting_get_preset_count(setting) == 0);
    flipper_format_free(fff_odd_3);

    /* 4. Invalid hex tokens (even count, fails in flipper_format_read_hex) */
    FlipperFormat* fff_bad_hex = make_fff_from_str("Custom_preset_data: 02 ZZ\n");
    assert(!subghz_setting_load_custom_preset(setting, "CUSTOM", fff_bad_hex));
    assert(subghz_setting_get_preset_count(setting) == 0);
    flipper_format_free(fff_bad_hex);

    /* 5. Oversized data (514 bytes > 512-byte upper bound) */
    char oversized[4096];
    size_t pos = (size_t)snprintf(oversized, sizeof(oversized), "Custom_preset_data:");
    for(size_t i = 0; i < 514; i++) {
        pos += (size_t)snprintf(
            oversized + pos, sizeof(oversized) - pos, " %02X", (unsigned)(i & 0xFF));
    }
    snprintf(oversized + pos, sizeof(oversized) - pos, "\n");
    FlipperFormat* fff_oversized = make_fff_from_str(oversized);
    assert(!subghz_setting_load_custom_preset(setting, "CUSTOM", fff_oversized));
    assert(subghz_setting_get_preset_count(setting) == 0);
    flipper_format_free(fff_oversized);

    subghz_setting_free(setting);
}

/* Verify valid custom presets (including exact 512-byte boundary) load with
 * exact name, size, and byte contents. */
static void test_valid_and_boundary_presets(void) {
    SubGhzSetting* setting = subghz_setting_alloc();
    assert(setting != NULL);

    /* Typical CC1101 custom preset (46 bytes, matching built-in FM95). */
    FlipperFormat* fff_fm95 =
        make_fff_from_str("Custom_preset_data: "
                          "02 0D 0B 06 08 32 07 04 14 00 13 02 12 04 11 83 10 67 15 24 "
                          "18 18 19 16 1D 91 1C 00 1B 07 20 FB 22 10 21 56 00 00 C0 00 "
                          "00 00 00 00 00 00\n");
    assert(subghz_setting_load_custom_preset(setting, "FM95", fff_fm95));
    assert(subghz_setting_get_preset_count(setting) == 1);
    assert(strcmp(subghz_setting_get_preset_name(setting, 0), "FM95") == 0);
    assert(subghz_setting_get_preset_data_size(setting, 0) == 46);
    const uint8_t* fm95_data = subghz_setting_get_preset_data(setting, 0);
    assert(fm95_data[0] == 0x02 && fm95_data[1] == 0x0D);
    assert(fm95_data[36] == 0x00 && fm95_data[37] == 0x00 && fm95_data[38] == 0xC0);
    flipper_format_free(fff_fm95);

    /* Boundary valid size: exactly 512 bytes. */
    char max_valid[4096];
    size_t pos = (size_t)snprintf(max_valid, sizeof(max_valid), "Custom_preset_data:");
    for(size_t i = 0; i < 512; i++) {
        pos += (size_t)snprintf(
            max_valid + pos, sizeof(max_valid) - pos, " %02X", (unsigned)(i & 0xFF));
    }
    snprintf(max_valid + pos, sizeof(max_valid) - pos, "\n");
    FlipperFormat* fff_max = make_fff_from_str(max_valid);
    assert(subghz_setting_load_custom_preset(setting, "MAX512", fff_max));
    assert(subghz_setting_get_preset_count(setting) == 2);
    assert(strcmp(subghz_setting_get_preset_name(setting, 1), "MAX512") == 0);
    assert(subghz_setting_get_preset_data_size(setting, 1) == 512);
    const uint8_t* max_data = subghz_setting_get_preset_data(setting, 1);
    for(size_t i = 0; i < 512; i++) {
        assert(max_data[i] == (uint8_t)(i & 0xFF));
    }
    flipper_format_free(fff_max);

    subghz_setting_free(setting);
}

/* Verify subghz_setting_load() skips malformed custom presets in setting_user
 * without leaving broken entries and continues loading subsequent valid ones. */
static void test_setting_user_skips_bad_preset_and_continues(const char* work_dir) {
    char path[512];
    snprintf(path, sizeof(path), "%s/setting_user", work_dir);
    write_text_file(
        path,
        "Filetype: Flipper SubGhz Setting File\n"
        "Version: 1\n"
        "Add_standard_frequencies: true\n"
        "Custom_preset_name: Good1\n"
        "Custom_preset_module: CC1101\n"
        "Custom_preset_data: 02 0D 00 00 C0 00 00 00 00 00 00 00\n"
        "Custom_preset_name: BadOdd\n"
        "Custom_preset_module: CC1101\n"
        "Custom_preset_data: AA\n"
        "Custom_preset_name: BadHex\n"
        "Custom_preset_module: CC1101\n"
        "Custom_preset_data: 02 ZZ\n"
        "Custom_preset_name: Good2\n"
        "Custom_preset_module: CC1101\n"
        "Custom_preset_data: 02 0E 00 00 50 00 00 00 00 00 00 00\n");

    SubGhzSetting* setting = subghz_setting_alloc();
    assert(setting != NULL);

    subghz_setting_load(setting, path);

    /* 5 built-in default presets (AM270, AM650, FM238, FM476, FM12K) + Good1 + Good2. */
    assert(subghz_setting_get_preset_count(setting) == 7);
    assert(strcmp(subghz_setting_get_preset_name(setting, 5), "Good1") == 0);
    assert(subghz_setting_get_preset_data_size(setting, 5) == 12);
    assert(subghz_setting_get_preset_data(setting, 5)[1] == 0x0D);
    assert(strcmp(subghz_setting_get_preset_name(setting, 6), "Good2") == 0);
    assert(subghz_setting_get_preset_data_size(setting, 6) == 12);
    assert(subghz_setting_get_preset_data(setting, 6)[1] == 0x0E);

    /* Reloading again exercises subghz_setting_preset_reset() on populated presets. */
    subghz_setting_load(setting, path);
    assert(subghz_setting_get_preset_count(setting) == 7);

    subghz_setting_free(setting);
}

int main(int argc, char** argv) {
    assert(argc >= 2);
    const char* work_dir = argv[1];

    test_delete_then_malformed_no_double_free();
    test_malformed_inputs_rejected();
    test_valid_and_boundary_presets();
    test_setting_user_skips_bad_preset_and_continues(work_dir);

    printf("subghz_custom_preset: all tests passed\n");
    return 0;
}
