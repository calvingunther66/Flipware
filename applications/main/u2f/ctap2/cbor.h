/*
 * Definite-length CBOR encoder/decoder for CTAP2.
 * Adapted from ZeroFIDO (https://github.com/MinorGlitch/zerofido, commit 358ef94)
 * Copyright (C) 2026 Alex Stoyanov
 * Licensed under GPL-3.0-or-later.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint8_t* buf;
    size_t capacity;
    size_t offset;
} Fido2CborEncoder;

typedef struct {
    const uint8_t* ptr;
    const uint8_t* end;
} Fido2CborCursor;

static inline bool fido2_cbor_encoder_init(Fido2CborEncoder* enc, uint8_t* buf, size_t capacity) {
    if(!enc || !buf || capacity == 0) return false;
    enc->buf = buf;
    enc->capacity = capacity;
    enc->offset = 0;
    return true;
}

static inline size_t fido2_cbor_encoder_size(const Fido2CborEncoder* enc) {
    return enc->offset;
}

static inline void
    fido2_cbor_cursor_init(Fido2CborCursor* cursor, const uint8_t* data, size_t size) {
    cursor->ptr = data;
    cursor->end = data + size;
}

bool fido2_cbor_encode_uint(Fido2CborEncoder* enc, uint64_t value);
bool fido2_cbor_encode_int(Fido2CborEncoder* enc, int64_t value);
bool fido2_cbor_encode_bool(Fido2CborEncoder* enc, bool value);
bool fido2_cbor_encode_bytes(Fido2CborEncoder* enc, const uint8_t* data, size_t size);
bool fido2_cbor_encode_text(Fido2CborEncoder* enc, const char* text);
bool fido2_cbor_encode_text_n(Fido2CborEncoder* enc, const char* text, size_t size);
bool fido2_cbor_encode_map(Fido2CborEncoder* enc, size_t pairs);
bool fido2_cbor_encode_array(Fido2CborEncoder* enc, size_t items);
bool fido2_cbor_encode_p256_cose_key(
    Fido2CborEncoder* enc,
    int64_t alg,
    const uint8_t* x,
    size_t x_size,
    const uint8_t* y,
    size_t y_size);

bool fido2_cbor_read_uint(Fido2CborCursor* cursor, uint64_t* value);
bool fido2_cbor_read_int(Fido2CborCursor* cursor, int64_t* value);
bool fido2_cbor_read_bool(Fido2CborCursor* cursor, bool* value);
bool fido2_cbor_read_bytes_ptr(Fido2CborCursor* cursor, const uint8_t** data, size_t* size);
bool fido2_cbor_read_text_ptr(Fido2CborCursor* cursor, const uint8_t** data, size_t* size);
bool fido2_cbor_read_map_start(Fido2CborCursor* cursor, size_t* pairs);
bool fido2_cbor_read_array_start(Fido2CborCursor* cursor, size_t* items);
bool fido2_cbor_skip(Fido2CborCursor* cursor);
