#include "somfy_common.h"

#include "../blocks/custom_btn_i.h"
#include "../blocks/math.h"

#define SOMFY_WAKEUP_HIGH_US  9415U
#define SOMFY_WAKEUP_LOW_US   89565U
#define SOMFY_SW_SYNC_HIGH_US 4550U

uint8_t subghz_protocol_somfy_common_crc(uint64_t data) {
    uint8_t crc = 0;
    data &= 0xFFF0FFFFFFFFFF;
    for(uint8_t i = 0; i < 56; i += 8) {
        crc = crc ^ (data >> i) ^ (data >> (i + 4));
    }
    return crc & 0xf;
}

void subghz_protocol_somfy_common_update_rolling_counter(uint32_t* cnt) {
    furi_assert(cnt);

    // Check for OFEX (overflow experimental) mode
    if(furi_hal_subghz_get_rolling_counter_mult() != -0x7FFFFFFF) {
        // standart counter mode. PULL data from subghz_block_generic_global variables
        if(!subghz_block_generic_global_counter_override_get(cnt)) {
            // if counter_override_get return FALSE then counter was not changed and we increase counter by standart mult value
            if((*cnt + furi_hal_subghz_get_rolling_counter_mult()) > 0xFFFF) {
                *cnt = 0;
            } else {
                *cnt += furi_hal_subghz_get_rolling_counter_mult();
            }
        }
    } else {
        if((*cnt + 0x1) > 0xFFFF) {
            *cnt = 0;
        } else if(*cnt >= 0x1 && *cnt != 0xFFFE) {
            *cnt = 0xFFFE;
        } else {
            (*cnt)++;
        }
    }
}

uint64_t subghz_protocol_somfy_common_pack_frame(
    uint8_t frame0,
    uint8_t frame1_high_nibble,
    uint16_t cnt,
    uint32_t serial) {
    uint8_t frame[7];
    frame[0] = frame0;
    frame[1] = frame1_high_nibble & 0xF0;
    frame[2] = cnt >> 8;
    frame[3] = cnt;
    frame[4] = serial >> 16;
    frame[5] = serial >> 8;
    frame[6] = serial;

    uint8_t checksum = 0;
    for(uint8_t i = 0; i < 7; i++) {
        checksum = checksum ^ frame[i] ^ (frame[i] >> 4);
    }
    checksum &= 0xF;

    frame[1] |= checksum;

    for(uint8_t i = 1; i < 7; i++) {
        frame[i] ^= frame[i - 1];
    }

    uint64_t data = 0;
    for(uint8_t i = 0; i < 7; ++i) {
        data <<= 8;
        data |= frame[i];
    }
    return data;
}

size_t subghz_protocol_somfy_common_encoder_append_manchester(
    LevelDuration* upload,
    size_t index,
    uint64_t data,
    uint8_t bit_count,
    uint32_t te_short) {
    furi_assert(upload);
    furi_assert(index > 0);

    for(uint8_t i = bit_count; i > 0; i--) {
        if(bit_read(data, i - 1)) {
            if(upload[index - 1].level == LEVEL_DURATION_LEVEL_LOW) {
                upload[index - 1].duration *= 2; // 00
                upload[index++] = level_duration_make(true, te_short); // 1
            } else {
                upload[index++] = level_duration_make(false, te_short); // 0
                upload[index++] = level_duration_make(true, te_short); // 1
            }
        } else {
            if(upload[index - 1].level == LEVEL_DURATION_LEVEL_HIGH) {
                upload[index - 1].duration *= 2; // 11
                upload[index++] = level_duration_make(false, te_short); // 0
            } else {
                upload[index++] = level_duration_make(true, te_short); // 1
                upload[index++] = level_duration_make(false, te_short); // 0
            }
        }
    }
    return index;
}

static size_t subghz_protocol_somfy_common_append_frame(
    LevelDuration* upload,
    size_t index,
    const SubGhzBlockGeneric* generic,
    const SubGhzProtocolSomfyUploadConfig* config,
    uint8_t hw_sync_count,
    uint8_t data_bits) {
    // Hardware sync
    for(uint8_t i = 0; i < hw_sync_count; ++i) {
        upload[index++] = level_duration_make(true, config->te_short * 4); // 1
        upload[index++] = level_duration_make(false, config->te_short * 4); // 0
    }
    // Software sync
    upload[index++] = level_duration_make(true, SOMFY_SW_SYNC_HIGH_US); // 1
    upload[index++] = level_duration_make(false, config->te_short); // 0

    // Send key data MSB manchester
    index = subghz_protocol_somfy_common_encoder_append_manchester(
        upload, index, generic->data, data_bits, config->te_short);

    if(config->seed_bits > 0) {
        index = subghz_protocol_somfy_common_encoder_append_manchester(
            upload, index, generic->seed, config->seed_bits, config->te_short);
    }

    // Inter-frame silence
    if(upload[index - 1].level == LEVEL_DURATION_LEVEL_LOW) {
        upload[index - 1].duration += config->inter_frame_silence;
    } else {
        upload[index++] = level_duration_make(false, config->inter_frame_silence);
    }

    return index;
}

bool subghz_protocol_somfy_common_encoder_build_upload(
    SubGhzProtocolBlockEncoder* encoder,
    const SubGhzBlockGeneric* generic,
    const SubGhzProtocolSomfyUploadConfig* config,
    const char* tag) {
    furi_assert(encoder);
    furi_assert(generic);
    furi_assert(config);
    UNUSED(tag);

    if(generic->data_count_bit < config->seed_bits) {
        return false;
    }
    uint8_t data_bits = generic->data_count_bit - config->seed_bits;

    size_t index = 0;

    // Wake up
    encoder->upload[index++] = level_duration_make(true, SOMFY_WAKEUP_HIGH_US); // 1
    encoder->upload[index++] = level_duration_make(false, SOMFY_WAKEUP_LOW_US); // 0

    // Initial frame
    index = subghz_protocol_somfy_common_append_frame(
        encoder->upload, index, generic, config, config->hw_sync_initial, data_bits);

    // Repeat frames
    for(uint8_t i = 0; i < config->repeat_frames; ++i) {
        index = subghz_protocol_somfy_common_append_frame(
            encoder->upload, index, generic, config, config->hw_sync_repeat, data_bits);
    }

    // Optional final inter-frame silence adjustment
    if(config->final_silence_adjust > 0) {
        encoder->upload[index - 1].duration += config->final_silence_adjust;
    }

    if(index > encoder->size_upload) {
        FURI_LOG_E(tag, "Size upload exceeds allocated encoder buffer.");
        return false;
    }

    encoder->size_upload = index;
    return true;
}

bool subghz_protocol_somfy_common_update_key(
    FlipperFormat* flipper_format,
    uint64_t data,
    const char* tag) {
    furi_assert(flipper_format);
    UNUSED(tag);

    if(!flipper_format_rewind(flipper_format)) {
        FURI_LOG_E(tag, "Rewind error");
        return false;
    }
    uint8_t key_data[sizeof(uint64_t)] = {0};
    for(size_t i = 0; i < sizeof(uint64_t); i++) {
        key_data[sizeof(uint64_t) - i - 1] = (data >> (i * 8)) & 0xFF;
    }
    if(!flipper_format_update_hex(flipper_format, "Key", key_data, sizeof(uint64_t))) {
        FURI_LOG_E(tag, "Unable to add Key");
        return false;
    }
    return true;
}

void subghz_protocol_somfy_common_decoder_reset(SubGhzProtocolSomfyDecoder* instance) {
    furi_assert(instance);
    instance->decoder.parser_step = SomfyDecoderStepReset;
    manchester_advance(
        instance->manchester_saved_state,
        ManchesterEventReset,
        &instance->manchester_saved_state,
        NULL);
}

void subghz_protocol_somfy_common_decoder_feed(
    SubGhzProtocolSomfyDecoder* instance,
    const SubGhzProtocolSomfyDecoderConfig* config,
    bool level,
    uint32_t duration) {
    furi_assert(instance);
    furi_assert(config);
    furi_assert(config->timing);

    const SubGhzBlockConst* timing = config->timing;
    ManchesterEvent event = ManchesterEventReset;

    switch(instance->decoder.parser_step) {
    case SomfyDecoderStepReset:
        if((level) && (DURATION_DIFF(duration, timing->te_short * 4) < timing->te_delta * 4)) {
            instance->decoder.parser_step = SomfyDecoderStepFoundPreambula;
            instance->header_count++;
        }
        break;
    case SomfyDecoderStepFoundPreambula:
        if((!level) && (DURATION_DIFF(duration, timing->te_short * 4) < timing->te_delta * 4)) {
            instance->decoder.parser_step = SomfyDecoderStepCheckPreambula;
        } else {
            instance->header_count = 0;
            instance->decoder.parser_step = SomfyDecoderStepReset;
        }
        break;
    case SomfyDecoderStepCheckPreambula:
        if(level) {
            if(DURATION_DIFF(duration, timing->te_short * 4) < timing->te_delta * 4) {
                instance->decoder.parser_step = SomfyDecoderStepFoundPreambula;
                instance->header_count++;
            } else if(
                (instance->header_count > 1) &&
                (DURATION_DIFF(duration, timing->te_short * 7) < timing->te_delta * 4)) {
                instance->decoder.parser_step = SomfyDecoderStepDecoderData;
                instance->decoder.decode_data = 0;
                instance->decoder.decode_count_bit = 0;
                instance->header_count = 0;
                if(config->capture_seed) {
                    instance->generic.seed = 0;
                }
                manchester_advance(
                    instance->manchester_saved_state,
                    ManchesterEventReset,
                    &instance->manchester_saved_state,
                    NULL);
                manchester_advance(
                    instance->manchester_saved_state,
                    ManchesterEventLongHigh,
                    &instance->manchester_saved_state,
                    NULL);
            }
        }
        break;

    case SomfyDecoderStepDecoderData:
        if(!level) {
            if(DURATION_DIFF(duration, timing->te_short) < timing->te_delta) {
                event = ManchesterEventShortLow;
            } else if(DURATION_DIFF(duration, timing->te_long) < timing->te_delta) {
                event = ManchesterEventLongLow;
            } else if(duration >= (timing->te_long + timing->te_delta)) {
                if(instance->decoder.decode_count_bit == timing->min_count_bit_for_found) {
                    // Check CRC on the newly decoded frame
                    uint64_t data_tmp = instance->decoder.decode_data ^
                                        (instance->decoder.decode_data >> 8);
                    if(((data_tmp >> 40) & 0xF) == subghz_protocol_somfy_common_crc(data_tmp)) {
                        instance->generic.data = instance->decoder.decode_data;
                        instance->generic.data_count_bit = instance->decoder.decode_count_bit;

                        if(instance->base.callback) {
                            instance->base.callback(&instance->base, instance->base.context);
                        }
                    }
                }
                instance->decoder.decode_data = 0;
                instance->decoder.decode_count_bit = 0;
                manchester_advance(
                    instance->manchester_saved_state,
                    ManchesterEventReset,
                    &instance->manchester_saved_state,
                    NULL);
                manchester_advance(
                    instance->manchester_saved_state,
                    ManchesterEventLongHigh,
                    &instance->manchester_saved_state,
                    NULL);
                instance->decoder.parser_step = SomfyDecoderStepReset;
            } else {
                instance->decoder.parser_step = SomfyDecoderStepReset;
            }
        } else {
            if(DURATION_DIFF(duration, timing->te_short) < timing->te_delta) {
                event = ManchesterEventShortHigh;
            } else if(DURATION_DIFF(duration, timing->te_long) < timing->te_delta) {
                event = ManchesterEventLongHigh;
            } else {
                instance->decoder.parser_step = SomfyDecoderStepReset;
            }
        }
        if(event != ManchesterEventReset) {
            bool data;
            bool data_ok = manchester_advance(
                instance->manchester_saved_state, event, &instance->manchester_saved_state, &data);

            if(data_ok) {
                if(config->capture_seed && instance->decoder.decode_count_bit >= 56) {
                    instance->generic.seed = (instance->generic.seed << 1) | data;
                } else {
                    instance->decoder.decode_data = (instance->decoder.decode_data << 1) | data;
                }
                instance->decoder.decode_count_bit++;
            }
        }
        break;
    }
}

void subghz_protocol_somfy_common_parse_remote(
    SubGhzBlockGeneric* instance,
    uint8_t btn_shift,
    uint8_t max_custom_btn) {
    furi_assert(instance);

    uint64_t data = instance->data ^ (instance->data >> 8);
    instance->btn = (data >> btn_shift) & 0xF;
    instance->cnt = (data >> 24) & 0xFFFF;
    instance->serial = data & 0xFFFFFF;

    // Save original button for later use
    if(subghz_custom_btn_get_original() == 0) {
        subghz_custom_btn_set_original(instance->btn);
    }
    subghz_custom_btn_set_max(max_custom_btn);
}

void subghz_protocol_somfy_common_publish_global_state(const SubGhzBlockGeneric* instance) {
    furi_assert(instance);

    subghz_block_generic_global.cnt_is_available = true;
    subghz_block_generic_global.cnt_length_bit = 16;
    subghz_block_generic_global.current_cnt = instance->cnt;

    subghz_block_generic_global.btn_is_available = true;
    subghz_block_generic_global.current_btn = instance->btn;
    subghz_block_generic_global.btn_length_bit = 4;
}
