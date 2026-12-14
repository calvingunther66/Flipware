#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef enum {
    CompressTypeHeatshrink = 0,
} CompressType;

typedef struct {
    int dummy;
} CompressConfigHeatshrink;

static const CompressConfigHeatshrink compress_config_heatshrink_default = {0};

typedef struct {
    int dummy;
} Compress;

static inline Compress* compress_alloc(CompressType type, const void* config) {
    (void)type;
    (void)config;
    static Compress c;
    return &c;
}

static inline void compress_free(Compress* compress) {
    (void)compress;
}

static inline bool compress_encode(
    Compress* compress,
    uint8_t* in,
    size_t in_size,
    uint8_t* out,
    size_t out_cap,
    size_t* out_size) {
    (void)compress;
    if(in_size > out_cap) return false;
    memcpy(out, in, in_size);
    *out_size = in_size;
    return true;
}

static inline bool compress_decode(
    Compress* compress,
    uint8_t* in,
    size_t in_size,
    uint8_t* out,
    size_t out_cap,
    size_t* out_size) {
    (void)compress;
    if(in_size > out_cap) return false;
    memcpy(out, in, in_size);
    *out_size = in_size;
    return true;
}
