#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

typedef uint16_t pb_size_t;

typedef struct pb_bytes_array_s {
    pb_size_t size;
    uint8_t bytes[1];
} pb_bytes_array_t;

#define PB_BYTES_ARRAY_T_ALLOCSIZE(n) (offsetof(pb_bytes_array_t, bytes) + (n))

typedef struct pb_istream_s pb_istream_t;
typedef struct pb_field_s pb_field_t;
typedef struct pb_msgdesc_s {
    int dummy;
} pb_msgdesc_t;

void pb_release(const pb_msgdesc_t* fields, void* dest_struct);
