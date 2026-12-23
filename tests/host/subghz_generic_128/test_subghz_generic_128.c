#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <furi.h>
#include <furi_hal.h>
#include <lib/flipper_format/flipper_format.h>
#include <lib/flipper_format/flipper_format_i.h>
#include <lib/toolbox/stream/stream.h>
#include <lib/toolbox/stream/string_stream.h>
#include <lib/subghz/blocks/generic_i.h>
#include <lib/subghz/blocks/custom_btn_i.h>
#include <lib/subghz/subghz_keystore.h>
#include <lib/subghz/protocols/keeloq_common.h>
#include <lib/subghz/protocols/kinggates_stylo_4k.h>
#include <lib/subghz/protocols/beninca_arc.h>
#include <lib/subghz/protocols/jarolift.h>
#include <lib/subghz/protocols/public_api.h>

struct SubGhzKeystore {
    SubGhzKeyArray_t data;
};

struct SubGhzEnvironment {
    SubGhzKeystore* keystore;
};

int32_t furi_hal_subghz_get_rolling_counter_mult(void) {
    return 1;
}

size_t memmgr_heap_get_max_free_block(void) {
    return 64 * 1024;
}

SubGhzKeystore* subghz_environment_get_keystore(SubGhzEnvironment* instance) {
    return instance->keystore;
}

SubGhzKeyArray_t* subghz_keystore_get_data(SubGhzKeystore* instance) {
    return &instance->data;
}

/* Stubs for file/buffered streams referenced by flipper_format.c (unused by string stream) */
Stream* file_stream_alloc(Storage* storage) {
    UNUSED(storage);
    return NULL;
}
Stream* buffered_file_stream_alloc(Storage* storage) {
    UNUSED(storage);
    return NULL;
}
bool file_stream_open(
    Stream* stream,
    const char* path,
    FS_AccessMode access_mode,
    FS_OpenMode open_mode) {
    UNUSED(stream);
    UNUSED(path);
    UNUSED(access_mode);
    UNUSED(open_mode);
    return false;
}
bool file_stream_close(Stream* stream) {
    UNUSED(stream);
    return false;
}
bool buffered_file_stream_open(
    Stream* stream,
    const char* path,
    FS_AccessMode access_mode,
    FS_OpenMode open_mode) {
    UNUSED(stream);
    UNUSED(path);
    UNUSED(access_mode);
    UNUSED(open_mode);
    return false;
}
bool buffered_file_stream_close(Stream* stream) {
    UNUSED(stream);
    return false;
}
bool buffered_file_stream_sync(Stream* stream) {
    UNUSED(stream);
    return false;
}
FS_Error file_stream_get_error(Stream* stream) {
    UNUSED(stream);
    return FSE_OK;
}

static void add_key(SubGhzKeystore* ks, uint16_t type, uint64_t key) {
    SubGhzKey* entry = SubGhzKeyArray_push_raw(ks->data);
    entry->name = furi_string_alloc_set("TestKey");
    entry->key = key;
    entry->type = type;
}

static void free_keystore(SubGhzKeystore* ks) {
    for
        M_EACH(entry, ks->data, SubGhzKeyArray_t) {
            furi_string_free(entry->name);
        }
    SubGhzKeyArray_clear(ks->data);
}

static void read_key_and_data(
    FlipperFormat* ff,
    uint8_t key_bytes[sizeof(uint64_t)],
    uint8_t data_bytes[sizeof(uint64_t)]) {
    assert(flipper_format_rewind(ff));
    assert(flipper_format_read_hex(ff, "Key", key_bytes, sizeof(uint64_t)));
    assert(flipper_format_rewind(ff));
    assert(flipper_format_read_hex(ff, "Data", data_bytes, sizeof(uint64_t)));
}

static void get_ff_string(FlipperFormat* ff, FuriString* out) {
    Stream* s = flipper_format_get_raw_stream(ff);
    size_t size = stream_size(s);
    assert(stream_rewind(s));
    char* buf = malloc(size + 1);
    assert(buf != NULL);
    assert(stream_read(s, (uint8_t*)buf, size) == size);
    buf[size] = '\0';
    furi_string_set_str(out, buf);
    free(buf);
}

static void test_generic_128_helpers_direct(void) {
    SubGhzRadioPreset preset = {
        .frequency = 433920000,
        .name = furi_string_alloc_set("AM650"),
    };

    SubGhzBlockGeneric src = {
        .protocol_name = "Test128",
        .data = 0x0123456789ABCDEFULL,
        .data_2 = 0xFEDCBA9876543210ULL,
        .data_count_bit = 128,
    };

    FlipperFormat* ff = flipper_format_string_alloc();
    assert(subghz_block_generic_serialize_128(&src, ff, &preset) == SubGhzProtocolStatusOk);

    // Verify exact big-endian hex formatting in serialized output
    FuriString* raw = furi_string_alloc();
    get_ff_string(ff, raw);
    assert(strstr(furi_string_get_cstr(raw), "Key: 01 23 45 67 89 AB CD EF\n") != NULL);
    assert(strstr(furi_string_get_cstr(raw), "Data: FE DC BA 98 76 54 32 10\n") != NULL);

    // Deserialize with matching bit count
    SubGhzBlockGeneric dst = {0};
    assert(
        subghz_block_generic_deserialize_128_check_count_bit(&dst, ff, 128) ==
        SubGhzProtocolStatusOk);
    assert(dst.data == src.data);
    assert(dst.data_2 == src.data_2);
    assert(dst.data_count_bit == 128);

    // Deserialize with mismatched bit count
    assert(
        subghz_block_generic_deserialize_128_check_count_bit(&dst, ff, 72) ==
        SubGhzProtocolStatusErrorValueBitCount);

    // Update both Key and Data in-place
    dst.data = 0x1122334455667788ULL;
    dst.data_2 = 0x99AABBCCDDEEFF00ULL;
    assert(subghz_block_generic_update_128(&dst, ff) == SubGhzProtocolStatusOk);

    get_ff_string(ff, raw);
    assert(strstr(furi_string_get_cstr(raw), "Key: 11 22 33 44 55 66 77 88\n") != NULL);
    assert(strstr(furi_string_get_cstr(raw), "Data: 99 AA BB CC DD EE FF 00\n") != NULL);

    // Re-read data_2 independently
    SubGhzBlockGeneric dst2 = {0};
    assert(subghz_block_generic_deserialize_data_2(&dst2, ff) == SubGhzProtocolStatusOk);
    assert(dst2.data_2 == 0x99AABBCCDDEEFF00ULL);

    // Error paths: missing Data field
    FlipperFormat* ff_no_data = flipper_format_string_alloc();
    assert(subghz_block_generic_serialize(&src, ff_no_data, &preset) == SubGhzProtocolStatusOk);
    assert(
        subghz_block_generic_deserialize_data_2(&dst2, ff_no_data) ==
        SubGhzProtocolStatusErrorParserOthers);
    assert(
        subghz_block_generic_deserialize_128_check_count_bit(&dst2, ff_no_data, 128) ==
        SubGhzProtocolStatusErrorParserOthers);
    assert(subghz_block_generic_update_128(&dst, ff_no_data) == SubGhzProtocolStatusError);

    flipper_format_free(ff_no_data);
    flipper_format_free(ff);
    furi_string_free(raw);
    furi_string_free(preset.name);
}

static void test_protocol_roundtrip(
    SubGhzEnvironment* env,
    const SubGhzProtocol* protocol,
    uint32_t expected_bits,
    bool (*create_fn)(void*, FlipperFormat*, SubGhzRadioPreset*),
    bool expect_key_change,
    bool expect_data_change) {
    SubGhzRadioPreset preset = {
        .frequency = 433920000,
        .name = furi_string_alloc_set("AM650"),
    };

    FlipperFormat* ff = flipper_format_string_alloc();
    FlipperFormat* ff_rt = flipper_format_string_alloc();
    FlipperFormat* ff_bad = flipper_format_string_alloc();
    FuriString* text1 = furi_string_alloc();
    FuriString* text2 = furi_string_alloc();

    void* encoder = protocol->encoder->alloc(env);
    void* decoder = protocol->decoder->alloc(env);

    subghz_custom_btns_reset();
    subghz_block_generic_global_reset(NULL);

    // 1. create_data
    assert(create_fn(encoder, ff, &preset));

    uint32_t bits = 0;
    assert(flipper_format_rewind(ff));
    assert(flipper_format_read_uint32(ff, "Bit", &bits, 1));
    assert(bits == expected_bits);

    uint8_t key_before[sizeof(uint64_t)] = {0};
    uint8_t data_before[sizeof(uint64_t)] = {0};
    read_key_and_data(ff, key_before, data_before);
    get_ff_string(ff, text1);

    // 2. decoder deserialize -> serialize produces identical .sub output
    assert(protocol->decoder->deserialize(decoder, ff) == SubGhzProtocolStatusOk);
    assert(protocol->decoder->serialize(decoder, ff_rt, &preset) == SubGhzProtocolStatusOk);
    get_ff_string(ff_rt, text2);
    assert(strcmp(furi_string_get_cstr(text1), furi_string_get_cstr(text2)) == 0);

    // 3. decoder error paths: wrong bit count & missing Data
    uint32_t wrong_bits = expected_bits - 1;
    assert(
        flipper_format_write_header_cstr(ff_bad, SUBGHZ_KEY_FILE_TYPE, SUBGHZ_KEY_FILE_VERSION));
    assert(flipper_format_write_uint32(ff_bad, "Bit", &wrong_bits, 1));
    assert(flipper_format_write_hex(ff_bad, "Key", key_before, sizeof(key_before)));
    assert(
        protocol->decoder->deserialize(decoder, ff_bad) == SubGhzProtocolStatusErrorValueBitCount);

    assert(flipper_format_rewind(ff_bad));
    assert(flipper_format_update_uint32(ff_bad, "Bit", &expected_bits, 1));
    assert(
        protocol->decoder->deserialize(decoder, ff_bad) == SubGhzProtocolStatusErrorParserOthers);

    // 4. encoder error path: missing Data
    assert(protocol->encoder->deserialize(encoder, ff_bad) == SubGhzProtocolStatusError);

    // 5. encoder deserialize with optional Repeat and in-place Key/Data update
    subghz_custom_btns_reset();
    subghz_block_generic_global_reset(NULL);
    assert(protocol->encoder->deserialize(encoder, ff) == SubGhzProtocolStatusOk);

    uint8_t key_after[sizeof(uint64_t)] = {0};
    uint8_t data_after[sizeof(uint64_t)] = {0};
    read_key_and_data(ff, key_after, data_after);
    if(expect_key_change) {
        assert(memcmp(key_before, key_after, sizeof(key_before)) != 0);
    }
    if(expect_data_change) {
        assert(memcmp(data_before, data_after, sizeof(data_before)) != 0);
    }

    // Updated file remains decodable
    assert(protocol->decoder->deserialize(decoder, ff) == SubGhzProtocolStatusOk);

    protocol->decoder->free(decoder);
    protocol->encoder->free(encoder);
    furi_string_free(text2);
    furi_string_free(text1);
    flipper_format_free(ff_bad);
    flipper_format_free(ff_rt);
    flipper_format_free(ff);
    furi_string_free(preset.name);
}

static bool create_kinggates(void* enc, FlipperFormat* ff, SubGhzRadioPreset* preset) {
    return subghz_protocol_kinggates_stylo_4k_create_data(
        enc, ff, 0x12345678, 0x7, 0x0042, preset);
}

static bool create_beninca_arc(void* enc, FlipperFormat* ff, SubGhzRadioPreset* preset) {
    return subghz_protocol_beninca_arc_create_data(enc, ff, 0x12345678, 0x02, 0x00000010, preset);
}

static bool create_jarolift(void* enc, FlipperFormat* ff, SubGhzRadioPreset* preset) {
    return subghz_protocol_jarolift_create_data(enc, ff, 0x021EB600, 0x8, 0x0059, preset);
}

int main(void) {
    test_generic_128_helpers_direct();

    SubGhzKeystore ks;
    SubGhzKeyArray_init(ks.data);
    add_key(&ks, 9u, 0x0123456789ABCDEFULL);
    add_key(&ks, KEELOQ_LEARNING_SIMPLE_KINGGATES, 0x0123456789ABCDEFULL);
    add_key(&ks, KEELOQ_LEARNING_NORMAL_JAROLIFT, 0x0123456789ABCDEFULL);

    SubGhzEnvironment env = {.keystore = &ks};

    test_protocol_roundtrip(
        &env, &subghz_protocol_kinggates_stylo_4k, 89, create_kinggates, false, true);
    test_protocol_roundtrip(
        &env, &subghz_protocol_beninca_arc, 128, create_beninca_arc, true, true);
    test_protocol_roundtrip(&env, &subghz_protocol_jarolift, 72, create_jarolift, true, false);

    free_keystore(&ks);
    printf("subghz_generic_128: PASS\n");
    return 0;
}
