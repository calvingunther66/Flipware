/*
 * Definite-length CBOR encoder/decoder for CTAP2.
 * Adapted from ZeroFIDO (https://github.com/MinorGlitch/zerofido, commit 358ef94)
 * Copyright (C) 2026 Alex Stoyanov
 * Licensed under GPL-3.0-or-later.
 */

#include "cbor.h"

#include <string.h>

enum {
    FIDO2_CBOR_MAJOR_UINT = 0,
    FIDO2_CBOR_MAJOR_NEGINT = 1,
    FIDO2_CBOR_MAJOR_BYTES = 2,
    FIDO2_CBOR_MAJOR_TEXT = 3,
    FIDO2_CBOR_MAJOR_ARRAY = 4,
    FIDO2_CBOR_MAJOR_MAP = 5,
    FIDO2_CBOR_MAJOR_SIMPLE = 7,
};

#define FIDO2_CBOR_SKIP_DEPTH_LIMIT 16U

static size_t fido2_cbor_remaining(const Fido2CborCursor* cursor) {
    return (size_t)(cursor->end - cursor->ptr);
}

static bool fido2_cbor_utf8_is_valid(const uint8_t* ptr, size_t size) {
    for(size_t i = 0; i < size;) {
        uint8_t lead = ptr[i];
        if(lead <= 0x7F) {
            ++i;
            continue;
        }
        if(lead >= 0xC2 && lead <= 0xDF) {
            if(i + 1 >= size || (ptr[i + 1] & 0xC0U) != 0x80U) return false;
            i += 2;
            continue;
        }
        if(lead == 0xE0) {
            if(i + 2 >= size || ptr[i + 1] < 0xA0 || ptr[i + 1] > 0xBF ||
               (ptr[i + 2] & 0xC0U) != 0x80U)
                return false;
            i += 3;
            continue;
        }
        if((lead >= 0xE1 && lead <= 0xEC) || (lead >= 0xEE && lead <= 0xEF)) {
            if(i + 2 >= size || (ptr[i + 1] & 0xC0U) != 0x80U || (ptr[i + 2] & 0xC0U) != 0x80U)
                return false;
            i += 3;
            continue;
        }
        if(lead == 0xED) {
            if(i + 2 >= size || ptr[i + 1] < 0x80 || ptr[i + 1] > 0x9F ||
               (ptr[i + 2] & 0xC0U) != 0x80U)
                return false;
            i += 3;
            continue;
        }
        if(lead == 0xF0) {
            if(i + 3 >= size || ptr[i + 1] < 0x90 || ptr[i + 1] > 0xBF ||
               (ptr[i + 2] & 0xC0U) != 0x80U || (ptr[i + 3] & 0xC0U) != 0x80U)
                return false;
            i += 4;
            continue;
        }
        if(lead >= 0xF1 && lead <= 0xF3) {
            if(i + 3 >= size || (ptr[i + 1] & 0xC0U) != 0x80U || (ptr[i + 2] & 0xC0U) != 0x80U ||
               (ptr[i + 3] & 0xC0U) != 0x80U)
                return false;
            i += 4;
            continue;
        }
        if(lead == 0xF4) {
            if(i + 3 >= size || ptr[i + 1] < 0x80 || ptr[i + 1] > 0x8F ||
               (ptr[i + 2] & 0xC0U) != 0x80U || (ptr[i + 3] & 0xC0U) != 0x80U)
                return false;
            i += 4;
            continue;
        }
        return false;
    }
    return true;
}

static bool fido2_cbor_append(Fido2CborEncoder* enc, const void* data, size_t size) {
    if(!enc || enc->offset > enc->capacity || size > enc->capacity - enc->offset ||
       (size > 0 && !data)) {
        return false;
    }
    if(size > 0) {
        memcpy(enc->buf + enc->offset, data, size);
        enc->offset += size;
    }
    return true;
}

static bool fido2_cbor_encode_head(Fido2CborEncoder* enc, uint8_t major, uint64_t value) {
    uint8_t head[9];
    size_t head_len = 1;

    if(value < 24) {
        head[0] = (uint8_t)((major << 5) | value);
    } else if(value <= UINT8_MAX) {
        head[0] = (uint8_t)((major << 5) | 24);
        head[1] = (uint8_t)value;
        head_len = 2;
    } else if(value <= UINT16_MAX) {
        head[0] = (uint8_t)((major << 5) | 25);
        head[1] = (uint8_t)(value >> 8);
        head[2] = (uint8_t)value;
        head_len = 3;
    } else if(value <= UINT32_MAX) {
        head[0] = (uint8_t)((major << 5) | 26);
        head[1] = (uint8_t)(value >> 24);
        head[2] = (uint8_t)(value >> 16);
        head[3] = (uint8_t)(value >> 8);
        head[4] = (uint8_t)value;
        head_len = 5;
    } else {
        head[0] = (uint8_t)((major << 5) | 27);
        for(size_t i = 0; i < 8; ++i) {
            head[i + 1] = (uint8_t)(value >> ((7 - i) * 8));
        }
        head_len = 9;
    }

    return fido2_cbor_append(enc, head, head_len);
}

bool fido2_cbor_encode_uint(Fido2CborEncoder* enc, uint64_t value) {
    return fido2_cbor_encode_head(enc, FIDO2_CBOR_MAJOR_UINT, value);
}

bool fido2_cbor_encode_int(Fido2CborEncoder* enc, int64_t value) {
    if(value >= 0) {
        return fido2_cbor_encode_head(enc, FIDO2_CBOR_MAJOR_UINT, (uint64_t)value);
    }
    return fido2_cbor_encode_head(enc, FIDO2_CBOR_MAJOR_NEGINT, (uint64_t)(-1 - value));
}

bool fido2_cbor_encode_bool(Fido2CborEncoder* enc, bool value) {
    uint8_t byte = (FIDO2_CBOR_MAJOR_SIMPLE << 5) | (uint8_t)(value ? 21 : 20);
    return fido2_cbor_append(enc, &byte, 1);
}

bool fido2_cbor_encode_bytes(Fido2CborEncoder* enc, const uint8_t* data, size_t size) {
    return fido2_cbor_encode_head(enc, FIDO2_CBOR_MAJOR_BYTES, size) &&
           (size == 0 || fido2_cbor_append(enc, data, size));
}

bool fido2_cbor_encode_text(Fido2CborEncoder* enc, const char* text) {
    return fido2_cbor_encode_text_n(enc, text, strlen(text));
}

bool fido2_cbor_encode_text_n(Fido2CborEncoder* enc, const char* text, size_t size) {
    return fido2_cbor_encode_head(enc, FIDO2_CBOR_MAJOR_TEXT, size) &&
           (size == 0 || fido2_cbor_append(enc, text, size));
}

bool fido2_cbor_encode_map(Fido2CborEncoder* enc, size_t pairs) {
    return fido2_cbor_encode_head(enc, FIDO2_CBOR_MAJOR_MAP, pairs);
}

bool fido2_cbor_encode_array(Fido2CborEncoder* enc, size_t items) {
    return fido2_cbor_encode_head(enc, FIDO2_CBOR_MAJOR_ARRAY, items);
}

bool fido2_cbor_encode_p256_cose_key(
    Fido2CborEncoder* enc,
    int64_t alg,
    const uint8_t* x,
    size_t x_size,
    const uint8_t* y,
    size_t y_size) {
    return fido2_cbor_encode_map(enc, 5) && fido2_cbor_encode_int(enc, 1) &&
           fido2_cbor_encode_int(enc, 2) && fido2_cbor_encode_int(enc, 3) &&
           fido2_cbor_encode_int(enc, alg) && fido2_cbor_encode_int(enc, -1) &&
           fido2_cbor_encode_int(enc, 1) && fido2_cbor_encode_int(enc, -2) &&
           fido2_cbor_encode_bytes(enc, x, x_size) && fido2_cbor_encode_int(enc, -3) &&
           fido2_cbor_encode_bytes(enc, y, y_size);
}

static bool fido2_cbor_read_head(Fido2CborCursor* cursor, uint8_t* major, uint64_t* value) {
    if(cursor->ptr >= cursor->end) return false;

    uint8_t byte = *cursor->ptr++;
    *major = byte >> 5;
    uint8_t info = byte & 0x1F;

    if(info < 24) {
        *value = info;
        return true;
    }
    if(info == 24) {
        if(fido2_cbor_remaining(cursor) < 1) return false;
        *value = *cursor->ptr++;
        return *value >= 24;
    }
    if(info == 25) {
        if(fido2_cbor_remaining(cursor) < 2) return false;
        *value = ((uint64_t)cursor->ptr[0] << 8) | cursor->ptr[1];
        cursor->ptr += 2;
        return *value > UINT8_MAX;
    }
    if(info == 26) {
        if(fido2_cbor_remaining(cursor) < 4) return false;
        *value = ((uint64_t)cursor->ptr[0] << 24) | ((uint64_t)cursor->ptr[1] << 16) |
                 ((uint64_t)cursor->ptr[2] << 8) | cursor->ptr[3];
        cursor->ptr += 4;
        return *value > UINT16_MAX;
    }
    if(info == 27) {
        if(fido2_cbor_remaining(cursor) < 8) return false;
        *value = ((uint64_t)cursor->ptr[0] << 56) | ((uint64_t)cursor->ptr[1] << 48) |
                 ((uint64_t)cursor->ptr[2] << 40) | ((uint64_t)cursor->ptr[3] << 32) |
                 ((uint64_t)cursor->ptr[4] << 24) | ((uint64_t)cursor->ptr[5] << 16) |
                 ((uint64_t)cursor->ptr[6] << 8) | cursor->ptr[7];
        cursor->ptr += 8;
        return *value > UINT32_MAX;
    }
    return false;
}

bool fido2_cbor_read_uint(Fido2CborCursor* cursor, uint64_t* value) {
    uint8_t major = 0;
    if(!fido2_cbor_read_head(cursor, &major, value)) return false;
    return major == FIDO2_CBOR_MAJOR_UINT;
}

bool fido2_cbor_read_int(Fido2CborCursor* cursor, int64_t* value) {
    uint8_t major = 0;
    uint64_t raw = 0;
    if(!fido2_cbor_read_head(cursor, &major, &raw)) return false;
    if(major == FIDO2_CBOR_MAJOR_UINT) {
        if(raw > INT64_MAX) return false;
        *value = (int64_t)raw;
        return true;
    }
    if(major == FIDO2_CBOR_MAJOR_NEGINT) {
        if(raw > INT64_MAX) return false;
        *value = -1 - (int64_t)raw;
        return true;
    }
    return false;
}

bool fido2_cbor_read_bool(Fido2CborCursor* cursor, bool* value) {
    if(cursor->ptr >= cursor->end) return false;
    uint8_t byte = *cursor->ptr++;
    if(byte == ((FIDO2_CBOR_MAJOR_SIMPLE << 5) | 20)) {
        *value = false;
        return true;
    }
    if(byte == ((FIDO2_CBOR_MAJOR_SIMPLE << 5) | 21)) {
        *value = true;
        return true;
    }
    return false;
}

bool fido2_cbor_read_bytes_ptr(Fido2CborCursor* cursor, const uint8_t** data, size_t* size) {
    uint8_t major = 0;
    uint64_t raw = 0;
    if(!fido2_cbor_read_head(cursor, &major, &raw) || major != FIDO2_CBOR_MAJOR_BYTES) {
        return false;
    }
    if(raw > (uint64_t)fido2_cbor_remaining(cursor)) return false;
    *data = cursor->ptr;
    *size = (size_t)raw;
    cursor->ptr += raw;
    return true;
}

bool fido2_cbor_read_text_ptr(Fido2CborCursor* cursor, const uint8_t** data, size_t* size) {
    uint8_t major = 0;
    uint64_t raw = 0;
    if(!fido2_cbor_read_head(cursor, &major, &raw) || major != FIDO2_CBOR_MAJOR_TEXT) {
        return false;
    }
    if(raw > (uint64_t)fido2_cbor_remaining(cursor)) return false;
    *data = cursor->ptr;
    *size = (size_t)raw;
    if(!fido2_cbor_utf8_is_valid(*data, *size)) return false;
    cursor->ptr += raw;
    return true;
}

bool fido2_cbor_read_map_start(Fido2CborCursor* cursor, size_t* pairs) {
    uint8_t major = 0;
    uint64_t raw = 0;
    if(!fido2_cbor_read_head(cursor, &major, &raw) || major != FIDO2_CBOR_MAJOR_MAP) {
        return false;
    }
    if(raw > (uint64_t)SIZE_MAX) return false;
    *pairs = (size_t)raw;
    return true;
}

bool fido2_cbor_read_array_start(Fido2CborCursor* cursor, size_t* items) {
    uint8_t major = 0;
    uint64_t raw = 0;
    if(!fido2_cbor_read_head(cursor, &major, &raw) || major != FIDO2_CBOR_MAJOR_ARRAY) {
        return false;
    }
    if(raw > (uint64_t)SIZE_MAX) return false;
    *items = (size_t)raw;
    return true;
}

static bool fido2_cbor_skip_read_head(Fido2CborCursor* cursor, uint8_t* major, uint64_t* value) {
    if(cursor->ptr >= cursor->end) return false;
    uint8_t byte = *cursor->ptr++;
    uint8_t info = byte & 0x1F;
    *major = byte >> 5;
    if(info < 24) {
        *value = info;
        return true;
    }
    if(info == 24) {
        if(fido2_cbor_remaining(cursor) < 1) return false;
        *value = *cursor->ptr++;
        return true;
    }
    if(info == 25) {
        if(fido2_cbor_remaining(cursor) < 2) return false;
        *value = ((uint64_t)cursor->ptr[0] << 8) | cursor->ptr[1];
        cursor->ptr += 2;
        return true;
    }
    if(info == 26) {
        if(fido2_cbor_remaining(cursor) < 4) return false;
        *value = ((uint64_t)cursor->ptr[0] << 24) | ((uint64_t)cursor->ptr[1] << 16) |
                 ((uint64_t)cursor->ptr[2] << 8) | cursor->ptr[3];
        cursor->ptr += 4;
        return true;
    }
    if(info == 27) {
        if(fido2_cbor_remaining(cursor) < 8) return false;
        *value = ((uint64_t)cursor->ptr[0] << 56) | ((uint64_t)cursor->ptr[1] << 48) |
                 ((uint64_t)cursor->ptr[2] << 40) | ((uint64_t)cursor->ptr[3] << 32) |
                 ((uint64_t)cursor->ptr[4] << 24) | ((uint64_t)cursor->ptr[5] << 16) |
                 ((uint64_t)cursor->ptr[6] << 8) | cursor->ptr[7];
        cursor->ptr += 8;
        return true;
    }
    return false;
}

static bool fido2_cbor_skip_inner(Fido2CborCursor* cursor, size_t depth) {
    uint8_t major = 0;
    uint64_t raw = 0;
    if(depth > FIDO2_CBOR_SKIP_DEPTH_LIMIT) return false;
    if(!fido2_cbor_skip_read_head(cursor, &major, &raw)) return false;

    switch(major) {
    case FIDO2_CBOR_MAJOR_UINT:
    case FIDO2_CBOR_MAJOR_NEGINT:
        return true;
    case FIDO2_CBOR_MAJOR_SIMPLE:
        return raw != 31;
    case FIDO2_CBOR_MAJOR_BYTES:
    case FIDO2_CBOR_MAJOR_TEXT:
        if(raw > (uint64_t)fido2_cbor_remaining(cursor)) return false;
        cursor->ptr += (size_t)raw;
        return true;
    case FIDO2_CBOR_MAJOR_ARRAY:
        for(size_t i = 0; i < raw; ++i) {
            if(!fido2_cbor_skip_inner(cursor, depth + 1)) return false;
        }
        return true;
    case FIDO2_CBOR_MAJOR_MAP:
        for(size_t i = 0; i < raw; ++i) {
            if(!fido2_cbor_skip_inner(cursor, depth + 1) ||
               !fido2_cbor_skip_inner(cursor, depth + 1))
                return false;
        }
        return true;
    default:
        return false;
    }
}

bool fido2_cbor_skip(Fido2CborCursor* cursor) {
    return fido2_cbor_skip_inner(cursor, 0);
}
