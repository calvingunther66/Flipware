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
#include <lib/subghz/blocks/generic.h>
#include <lib/subghz/blocks/custom_btn_i.h>
#include <lib/subghz/protocols/somfy_common.h>
#include <lib/subghz/protocols/somfy_keytis.h>
#include <lib/subghz/protocols/somfy_telis.h>
#include <lib/subghz/protocols/public_api.h>

static int32_t test_rolling_counter_mult = 1;

int32_t furi_hal_subghz_get_rolling_counter_mult(void) {
    return test_rolling_counter_mult;
}

size_t memmgr_heap_get_max_free_block(void) {
    return 64 * 1024;
}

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

static void reset_globals(void) {
    test_rolling_counter_mult = 1;
    subghz_block_generic_global_reset(NULL);
    subghz_custom_btn_set(SUBGHZ_CUSTOM_BTN_OK);
    subghz_custom_btn_set_original(0);
    subghz_custom_btn_set_max(0);
}

static void test_crc_and_pack_frame(void) {
    // Keytis documented vector: 0xA453537C4B9855 => decrypted 0xA4F7002F37D3CD (CRC = 0x7)
    uint64_t keytis_packed =
        subghz_protocol_somfy_common_pack_frame((0xA << 4) | 0x4, 0xF << 4, 0x002F, 0x37D3CD);
    assert(keytis_packed == 0xA453537C4B9855ULL);
    uint64_t keytis_dec = keytis_packed ^ (keytis_packed >> 8);
    assert(((keytis_dec >> 40) & 0xF) == 0x7);
    assert(subghz_protocol_somfy_common_crc(keytis_dec) == 0x7);

    // Telis documented vectors:
    // 0xA7232323312222 (cnt 0), 0xA7222223312222 (cnt 1), 0xA7212123312222 (cnt 2)
    uint64_t telis0 = subghz_protocol_somfy_common_pack_frame(0xA7, 0x8 << 4, 0x0000, 0x121300);
    uint64_t telis1 = subghz_protocol_somfy_common_pack_frame(0xA7, 0x8 << 4, 0x0001, 0x121300);
    uint64_t telis2 = subghz_protocol_somfy_common_pack_frame(0xA7, 0x8 << 4, 0x0002, 0x121300);
    assert(telis0 == 0xA7232323312222ULL);
    assert(telis1 == 0xA7222223312222ULL);
    assert(telis2 == 0xA7212123312222ULL);
    assert(subghz_protocol_somfy_common_crc(telis0 ^ (telis0 >> 8)) == 0x4);
    assert(subghz_protocol_somfy_common_crc(telis1 ^ (telis1 >> 8)) == 0x5);
    assert(subghz_protocol_somfy_common_crc(telis2 ^ (telis2 >> 8)) == 0x6);
}

static void test_rolling_counter(void) {
    reset_globals();

    // Standard increment
    uint32_t cnt = 0x0010;
    test_rolling_counter_mult = 3;
    subghz_protocol_somfy_common_update_rolling_counter(&cnt);
    assert(cnt == 0x0013);

    // Wraparound past 0xFFFF
    cnt = 0xFFFE;
    test_rolling_counter_mult = 2;
    subghz_protocol_somfy_common_update_rolling_counter(&cnt);
    assert(cnt == 0x0000);

    // Counter override
    cnt = 0x0010;
    test_rolling_counter_mult = 1;
    subghz_block_generic_global.cnt_length_bit = 16;
    subghz_block_generic_global_counter_override_set(0x1234);
    subghz_protocol_somfy_common_update_rolling_counter(&cnt);
    assert(cnt == 0x1234);

    // OFEX mode (-0x7FFFFFFF)
    test_rolling_counter_mult = -0x7FFFFFFF;
    cnt = 0;
    subghz_protocol_somfy_common_update_rolling_counter(&cnt);
    assert(cnt == 1);

    subghz_protocol_somfy_common_update_rolling_counter(&cnt);
    assert(cnt == 0xFFFE);

    subghz_protocol_somfy_common_update_rolling_counter(&cnt);
    assert(cnt == 0xFFFF);

    subghz_protocol_somfy_common_update_rolling_counter(&cnt);
    assert(cnt == 0);
}

typedef struct {
    size_t count;
} DecoderCallbackCtx;

static void decoder_callback(SubGhzProtocolDecoderBase* decoder, void* context) {
    UNUSED(decoder);
    DecoderCallbackCtx* ctx = context;
    ctx->count++;
}

static void test_keytis_roundtrip_and_loopback(void) {
    reset_globals();

    FlipperFormat* ff = flipper_format_string_alloc();
    FuriString* preset_name = furi_string_alloc_set("FuriHalSubGhzPresetOok650Async");
    SubGhzRadioPreset preset = {
        .frequency = 433420000,
        .name = preset_name,
        .data = NULL,
        .data_size = 0,
    };

    void* enc = subghz_protocol_encoder_somfy_keytis_alloc(NULL);
    assert(subghz_protocol_somfy_keytis_create_data(enc, ff, 0x37D3CD, 0x4, 0x002E, &preset));
    subghz_protocol_encoder_somfy_keytis_free(enc);

    // Verify Duration_Counter serialized and deserialized by decoder
    flipper_format_rewind(ff);
    void* dec = subghz_protocol_decoder_somfy_keytis_alloc(NULL);
    assert(subghz_protocol_decoder_somfy_keytis_deserialize(dec, ff) == SubGhzProtocolStatusOk);
    FuriString* text = furi_string_alloc();
    subghz_protocol_decoder_somfy_keytis_get_string(dec, text);
    assert(strstr(furi_string_get_cstr(text), "Somfy Keytis 80b") != NULL);
    assert(strstr(furi_string_get_cstr(text), "A453537C4B9855C40019") != NULL);
    assert(strstr(furi_string_get_cstr(text), "Sn:0x37D3CD") != NULL);
    assert(strstr(furi_string_get_cstr(text), "Cnt:002F") != NULL);
    assert(strstr(furi_string_get_cstr(text), "Btn:4 - Key_1") != NULL);
    subghz_protocol_decoder_somfy_keytis_free(dec);
    furi_string_free(text);

    // Encoder deserialize with Repeat=1 -> feed yielded samples into fresh decoder
    reset_globals();
    flipper_format_rewind(ff);
    uint32_t repeat_one = 1;
    assert(flipper_format_insert_or_update_uint32(ff, "Repeat", &repeat_one, 1));
    flipper_format_rewind(ff);

    enc = subghz_protocol_encoder_somfy_keytis_alloc(NULL);
    assert(subghz_protocol_encoder_somfy_keytis_deserialize(enc, ff) == SubGhzProtocolStatusOk);

    dec = subghz_protocol_decoder_somfy_keytis_alloc(NULL);
    SubGhzProtocolDecoderBase* dec_base = dec;
    DecoderCallbackCtx cb_ctx = {.count = 0};
    dec_base->callback = decoder_callback;
    dec_base->context = &cb_ctx;
    subghz_protocol_decoder_somfy_keytis_reset(dec);

    size_t sample_count = 0;
    LevelDuration first_two[2];
    while(true) {
        LevelDuration ld = subghz_protocol_encoder_somfy_keytis_yield(enc);
        if(level_duration_is_reset(ld)) break;
        if(sample_count < 2) first_two[sample_count] = ld;
        subghz_protocol_decoder_somfy_keytis_feed(
            dec, level_duration_get_level(ld), level_duration_get_duration(ld));
        sample_count++;
    }
    assert(sample_count > 100);
    assert(level_duration_get_level(first_two[0]) == true);
    assert(level_duration_get_duration(first_two[0]) == 9415);
    assert(level_duration_get_level(first_two[1]) == false);
    assert(level_duration_get_duration(first_two[1]) == 89565);
    // Initial frame + 2 repeat frames = 3 decoded callbacks
    assert(cb_ctx.count == 3);

    text = furi_string_alloc();
    subghz_protocol_decoder_somfy_keytis_get_string(dec, text);
    assert(strstr(furi_string_get_cstr(text), "Sn:0x37D3CD") != NULL);
    // Counter incremented once in create_data (0x2E->0x2F) and once in encoder_deserialize (0x2F->0x30)
    assert(strstr(furi_string_get_cstr(text), "Cnt:0030") != NULL);
    assert(strstr(furi_string_get_cstr(text), "C40019") != NULL);
    assert(strstr(furi_string_get_cstr(text), "Btn:4 - Key_1") != NULL);

    furi_string_free(text);
    subghz_protocol_decoder_somfy_keytis_free(dec);
    subghz_protocol_encoder_somfy_keytis_free(enc);
    flipper_format_free(ff);
    furi_string_free(preset_name);
}

static void test_telis_roundtrip_and_loopback(void) {
    reset_globals();

    FlipperFormat* ff = flipper_format_string_alloc();
    FuriString* preset_name = furi_string_alloc_set("FuriHalSubGhzPresetOok650Async");
    SubGhzRadioPreset preset = {
        .frequency = 433420000,
        .name = preset_name,
        .data = NULL,
        .data_size = 0,
    };

    void* enc = subghz_protocol_encoder_somfy_telis_alloc(NULL);
    assert(subghz_protocol_somfy_telis_create_data(enc, ff, 0x121300, 0x2, 0x0001, &preset));
    subghz_protocol_encoder_somfy_telis_free(enc);

    // Decoder deserialize + get_string
    flipper_format_rewind(ff);
    void* dec = subghz_protocol_decoder_somfy_telis_alloc(NULL);
    assert(subghz_protocol_decoder_somfy_telis_deserialize(dec, ff) == SubGhzProtocolStatusOk);
    FuriString* text = furi_string_alloc();
    subghz_protocol_decoder_somfy_telis_get_string(dec, text);
    assert(strstr(furi_string_get_cstr(text), "Somfy Telis 56b") != NULL);
    assert(strstr(furi_string_get_cstr(text), "Sn:0x121300") != NULL);
    assert(strstr(furi_string_get_cstr(text), "Cnt:0002") != NULL);
    assert(strstr(furi_string_get_cstr(text), "Btn:2 - Up") != NULL);
    subghz_protocol_decoder_somfy_telis_free(dec);
    furi_string_free(text);

    // Encoder deserialize with Repeat=1 -> feed yielded samples into fresh decoder
    reset_globals();
    flipper_format_rewind(ff);
    uint32_t repeat_one = 1;
    assert(flipper_format_insert_or_update_uint32(ff, "Repeat", &repeat_one, 1));
    flipper_format_rewind(ff);

    enc = subghz_protocol_encoder_somfy_telis_alloc(NULL);
    assert(subghz_protocol_encoder_somfy_telis_deserialize(enc, ff) == SubGhzProtocolStatusOk);

    dec = subghz_protocol_decoder_somfy_telis_alloc(NULL);
    SubGhzProtocolDecoderBase* dec_base = dec;
    DecoderCallbackCtx cb_ctx = {.count = 0};
    dec_base->callback = decoder_callback;
    dec_base->context = &cb_ctx;
    subghz_protocol_decoder_somfy_telis_reset(dec);

    size_t sample_count = 0;
    while(true) {
        LevelDuration ld = subghz_protocol_encoder_somfy_telis_yield(enc);
        if(level_duration_is_reset(ld)) break;
        subghz_protocol_decoder_somfy_telis_feed(
            dec, level_duration_get_level(ld), level_duration_get_duration(ld));
        sample_count++;
    }
    assert(sample_count > 100);
    assert(cb_ctx.count == 3);

    text = furi_string_alloc();
    subghz_protocol_decoder_somfy_telis_get_string(dec, text);
    assert(strstr(furi_string_get_cstr(text), "Sn:0x121300") != NULL);
    assert(strstr(furi_string_get_cstr(text), "Cnt:0003") != NULL);
    assert(strstr(furi_string_get_cstr(text), "Btn:2 - Up") != NULL);

    furi_string_free(text);
    subghz_protocol_decoder_somfy_telis_free(dec);
    subghz_protocol_encoder_somfy_telis_free(enc);
    flipper_format_free(ff);
    furi_string_free(preset_name);
}

static void test_invalid_crc_rejected(void) {
    // Build a single corrupted 56-bit (Telis) and 80-bit (Keytis) frame and verify both reject it
    LevelDuration upload[256];
    SubGhzProtocolBlockEncoder enc = {
        .upload = upload,
        .size_upload = 256,
    };

    // Valid Keytis frame is 0xA453537C4B9855; flip LSB to break CRC
    SubGhzBlockGeneric bad_keytis = {
        .data = 0xA453537C4B9854ULL,
        .seed = 0xC40019,
        .data_count_bit = 80,
    };
    const SubGhzProtocolSomfyUploadConfig keytis_cfg = {
        .te_short = 640,
        .hw_sync_initial = 4,
        .hw_sync_repeat = 0,
        .repeat_frames = 0,
        .inter_frame_silence = 30415,
        .final_silence_adjust = 0,
        .seed_bits = 24,
    };
    assert(subghz_protocol_somfy_common_encoder_build_upload(&enc, &bad_keytis, &keytis_cfg, "T"));

    void* dec_k = subghz_protocol_decoder_somfy_keytis_alloc(NULL);
    SubGhzProtocolDecoderBase* base_k = dec_k;
    DecoderCallbackCtx cb_k = {.count = 0};
    base_k->callback = decoder_callback;
    base_k->context = &cb_k;
    subghz_protocol_decoder_somfy_keytis_reset(dec_k);
    for(size_t i = 0; i < enc.size_upload; i++) {
        subghz_protocol_decoder_somfy_keytis_feed(
            dec_k, level_duration_get_level(upload[i]), level_duration_get_duration(upload[i]));
    }
    assert(cb_k.count == 0);
    subghz_protocol_decoder_somfy_keytis_free(dec_k);

    // Valid Telis frame is 0xA7232323312222; flip LSB to break CRC
    enc.size_upload = 256;
    SubGhzBlockGeneric bad_telis = {
        .data = 0xA7232323312223ULL,
        .seed = 0,
        .data_count_bit = 56,
    };
    const SubGhzProtocolSomfyUploadConfig telis_cfg = {
        .te_short = 640,
        .hw_sync_initial = 2,
        .hw_sync_repeat = 0,
        .repeat_frames = 0,
        .inter_frame_silence = 30415,
        .final_silence_adjust = 0,
        .seed_bits = 0,
    };
    assert(subghz_protocol_somfy_common_encoder_build_upload(&enc, &bad_telis, &telis_cfg, "T"));

    void* dec_t = subghz_protocol_decoder_somfy_telis_alloc(NULL);
    SubGhzProtocolDecoderBase* base_t = dec_t;
    DecoderCallbackCtx cb_t = {.count = 0};
    base_t->callback = decoder_callback;
    base_t->context = &cb_t;
    subghz_protocol_decoder_somfy_telis_reset(dec_t);
    for(size_t i = 0; i < enc.size_upload; i++) {
        subghz_protocol_decoder_somfy_telis_feed(
            dec_t, level_duration_get_level(upload[i]), level_duration_get_duration(upload[i]));
    }
    assert(cb_t.count == 0);
    subghz_protocol_decoder_somfy_telis_free(dec_t);
}

int main(void) {
    test_crc_and_pack_frame();
    test_rolling_counter();
    test_keytis_roundtrip_and_loopback();
    test_telis_roundtrip_and_loopback();
    test_invalid_crc_rejected();
    printf("subghz_somfy: PASS\n");
    return 0;
}
