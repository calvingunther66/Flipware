#pragma once

typedef struct {
    int unused;
} mbedtls_des3_context;

static inline void mbedtls_des3_init(mbedtls_des3_context* ctx) {
    (void)ctx;
}
