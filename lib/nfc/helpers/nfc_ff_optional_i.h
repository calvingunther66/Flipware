#pragma once

#include <flipper_format/flipper_format.h>
#include <flipper_format/flipper_format_i.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    FlipperFormat* ff;
    size_t start_pos;
    bool fast_mode;
} NfcFfLoader;

typedef enum {
    NfcFfOptionalNotFound,
    NfcFfOptionalLoaded,
    NfcFfOptionalError,
} NfcFfOptionalStatus;

static inline bool nfc_ff_loader_read_hex(
    const NfcFfLoader* loader,
    const char* key,
    uint8_t* data,
    const uint16_t data_size) {
    if(loader->fast_mode) {
        flipper_format_set_strict_mode(loader->ff, true);
        const bool ok = flipper_format_read_hex(loader->ff, key, data, data_size);
        flipper_format_set_strict_mode(loader->ff, false);
        return ok;
    }

    flipper_format_set_strict_mode(loader->ff, false);
    if(!flipper_format_seek(loader->ff, (int32_t)loader->start_pos, FlipperFormatOffsetFromStart)) {
        return false;
    }
    return flipper_format_read_hex(loader->ff, key, data, data_size);
}

static inline bool nfc_ff_loader_read_uint32(
    const NfcFfLoader* loader,
    const char* key,
    uint32_t* data,
    const uint16_t data_size) {
    if(loader->fast_mode) {
        flipper_format_set_strict_mode(loader->ff, true);
        const bool ok = flipper_format_read_uint32(loader->ff, key, data, data_size);
        flipper_format_set_strict_mode(loader->ff, false);
        return ok;
    }

    flipper_format_set_strict_mode(loader->ff, false);
    if(!flipper_format_seek(loader->ff, (int32_t)loader->start_pos, FlipperFormatOffsetFromStart)) {
        return false;
    }
    return flipper_format_read_uint32(loader->ff, key, data, data_size);
}

static inline bool nfc_ff_loader_read_bool(
    const NfcFfLoader* loader,
    const char* key,
    bool* data,
    const uint16_t data_size) {
    if(loader->fast_mode) {
        flipper_format_set_strict_mode(loader->ff, true);
        const bool ok = flipper_format_read_bool(loader->ff, key, data, data_size);
        flipper_format_set_strict_mode(loader->ff, false);
        return ok;
    }

    flipper_format_set_strict_mode(loader->ff, false);
    if(!flipper_format_seek(loader->ff, (int32_t)loader->start_pos, FlipperFormatOffsetFromStart)) {
        return false;
    }
    return flipper_format_read_bool(loader->ff, key, data, data_size);
}

static inline bool
    nfc_ff_loader_get_value_count(const NfcFfLoader* loader, const char* key, uint32_t* count) {
    if(loader->fast_mode) {
        flipper_format_set_strict_mode(loader->ff, true);
        const bool ok = flipper_format_get_value_count(loader->ff, key, count);
        flipper_format_set_strict_mode(loader->ff, false);
        return ok;
    }

    flipper_format_set_strict_mode(loader->ff, false);
    if(!flipper_format_seek(loader->ff, (int32_t)loader->start_pos, FlipperFormatOffsetFromStart)) {
        return false;
    }
    return flipper_format_get_value_count(loader->ff, key, count);
}

static inline NfcFfOptionalStatus nfc_ff_loader_optional_read_hex(
    const NfcFfLoader* loader,
    const char* key,
    uint8_t* data,
    const uint16_t data_size) {
    if(loader->fast_mode) {
        const size_t pos = flipper_format_tell(loader->ff);
        flipper_format_set_strict_mode(loader->ff, true);
        const bool ok = flipper_format_read_hex(loader->ff, key, data, data_size);
        flipper_format_set_strict_mode(loader->ff, false);
        if(ok) return NfcFfOptionalLoaded;
        flipper_format_seek(loader->ff, (int32_t)pos, FlipperFormatOffsetFromStart);
        return NfcFfOptionalNotFound;
    }

    flipper_format_set_strict_mode(loader->ff, false);
    if(!flipper_format_key_exist(loader->ff, key)) return NfcFfOptionalNotFound;
    if(!flipper_format_seek(loader->ff, (int32_t)loader->start_pos, FlipperFormatOffsetFromStart)) {
        return NfcFfOptionalError;
    }
    return flipper_format_read_hex(loader->ff, key, data, data_size) ? NfcFfOptionalLoaded :
                                                                       NfcFfOptionalError;
}

static inline NfcFfOptionalStatus nfc_ff_loader_optional_read_uint32(
    const NfcFfLoader* loader,
    const char* key,
    uint32_t* data,
    const uint16_t data_size) {
    if(loader->fast_mode) {
        const size_t pos = flipper_format_tell(loader->ff);
        flipper_format_set_strict_mode(loader->ff, true);
        const bool ok = flipper_format_read_uint32(loader->ff, key, data, data_size);
        flipper_format_set_strict_mode(loader->ff, false);
        if(ok) return NfcFfOptionalLoaded;
        flipper_format_seek(loader->ff, (int32_t)pos, FlipperFormatOffsetFromStart);
        return NfcFfOptionalNotFound;
    }

    flipper_format_set_strict_mode(loader->ff, false);
    if(!flipper_format_key_exist(loader->ff, key)) return NfcFfOptionalNotFound;
    if(!flipper_format_seek(loader->ff, (int32_t)loader->start_pos, FlipperFormatOffsetFromStart)) {
        return NfcFfOptionalError;
    }
    return flipper_format_read_uint32(loader->ff, key, data, data_size) ? NfcFfOptionalLoaded :
                                                                          NfcFfOptionalError;
}

static inline NfcFfOptionalStatus nfc_ff_loader_optional_read_bool(
    const NfcFfLoader* loader,
    const char* key,
    bool* data,
    const uint16_t data_size) {
    if(loader->fast_mode) {
        const size_t pos = flipper_format_tell(loader->ff);
        flipper_format_set_strict_mode(loader->ff, true);
        const bool ok = flipper_format_read_bool(loader->ff, key, data, data_size);
        flipper_format_set_strict_mode(loader->ff, false);
        if(ok) return NfcFfOptionalLoaded;
        flipper_format_seek(loader->ff, (int32_t)pos, FlipperFormatOffsetFromStart);
        return NfcFfOptionalNotFound;
    }

    flipper_format_set_strict_mode(loader->ff, false);
    if(!flipper_format_key_exist(loader->ff, key)) return NfcFfOptionalNotFound;
    if(!flipper_format_seek(loader->ff, (int32_t)loader->start_pos, FlipperFormatOffsetFromStart)) {
        return NfcFfOptionalError;
    }
    return flipper_format_read_bool(loader->ff, key, data, data_size) ? NfcFfOptionalLoaded :
                                                                        NfcFfOptionalError;
}

static inline NfcFfOptionalStatus nfc_ff_loader_optional_read_string(
    const NfcFfLoader* loader,
    const char* key,
    FuriString* data) {
    if(loader->fast_mode) {
        const size_t pos = flipper_format_tell(loader->ff);
        flipper_format_set_strict_mode(loader->ff, true);
        const bool ok = flipper_format_read_string(loader->ff, key, data);
        flipper_format_set_strict_mode(loader->ff, false);
        if(ok) return NfcFfOptionalLoaded;
        flipper_format_seek(loader->ff, (int32_t)pos, FlipperFormatOffsetFromStart);
        return NfcFfOptionalNotFound;
    }

    flipper_format_set_strict_mode(loader->ff, false);
    if(!flipper_format_key_exist(loader->ff, key)) return NfcFfOptionalNotFound;
    if(!flipper_format_seek(loader->ff, (int32_t)loader->start_pos, FlipperFormatOffsetFromStart)) {
        return NfcFfOptionalError;
    }
    return flipper_format_read_string(loader->ff, key, data) ? NfcFfOptionalLoaded :
                                                               NfcFfOptionalError;
}

static inline NfcFfOptionalStatus nfc_ff_loader_optional_get_value_count(
    const NfcFfLoader* loader,
    const char* key,
    uint32_t* count) {
    if(loader->fast_mode) {
        const size_t pos = flipper_format_tell(loader->ff);
        flipper_format_set_strict_mode(loader->ff, true);
        const bool ok = flipper_format_get_value_count(loader->ff, key, count);
        flipper_format_set_strict_mode(loader->ff, false);
        if(ok) return NfcFfOptionalLoaded;
        flipper_format_seek(loader->ff, (int32_t)pos, FlipperFormatOffsetFromStart);
        return NfcFfOptionalNotFound;
    }

    flipper_format_set_strict_mode(loader->ff, false);
    if(!flipper_format_key_exist(loader->ff, key)) return NfcFfOptionalNotFound;
    if(!flipper_format_seek(loader->ff, (int32_t)loader->start_pos, FlipperFormatOffsetFromStart)) {
        return NfcFfOptionalError;
    }
    return flipper_format_get_value_count(loader->ff, key, count) ? NfcFfOptionalLoaded :
                                                                    NfcFfOptionalError;
}

static inline bool nfc_ff_has_unconsumed_keys(FlipperFormat* ff) {
    Stream* stream = flipper_format_get_raw_stream(ff);
    const size_t pos = stream_tell(stream);
    bool has_key = false;
    bool in_comment = false;
    bool at_line_start = true;
    uint8_t buf[32];

    while(true) {
        const size_t read = stream_read(stream, buf, sizeof(buf));
        if(read == 0) break;

        for(size_t i = 0; i < read; i++) {
            const uint8_t c = buf[i];
            if(c == '\n') {
                in_comment = false;
                at_line_start = true;
            } else if(c == '\r' || c == ' ' || c == '\t') {
                // Ignore whitespace
            } else if(in_comment) {
                // Ignore comment body
            } else if(c == '#' && at_line_start) {
                in_comment = true;
                at_line_start = false;
            } else {
                has_key = true;
                break;
            }
        }

        if(has_key) break;
    }

    stream_seek(stream, (int32_t)pos, StreamOffsetFromStart);
    return has_key;
}

#ifdef __cplusplus
}
#endif
