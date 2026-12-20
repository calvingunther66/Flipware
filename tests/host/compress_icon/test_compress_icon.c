#define _POSIX_C_SOURCE 200809L

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <lib/toolbox/compress.h>

#define ASSERT_TRUE(cond, msg)                                                          \
    do {                                                                                \
        if(!(cond)) {                                                                   \
            fprintf(stderr, "FAIL %s:%d: %s (%s)\n", __FILE__, __LINE__, (msg), #cond); \
            exit(1);                                                                    \
        }                                                                               \
    } while(0)

#ifdef WRAP_ALLOCATORS
extern void* __real_malloc(size_t size);
extern void* __real_calloc(size_t nmemb, size_t size);
extern void __real_free(void* ptr);

static bool g_count_allocs = false;
static size_t g_malloc_calls = 0;
static size_t g_calloc_calls = 0;
static size_t g_free_calls = 0;

void* __wrap_malloc(size_t size) {
    if(g_count_allocs) {
        g_malloc_calls++;
    }
    return __real_malloc(size);
}

void* __wrap_calloc(size_t nmemb, size_t size) {
    if(g_count_allocs) {
        g_calloc_calls++;
    }
    return __real_calloc(nmemb, size);
}

void __wrap_free(void* ptr) {
    if(g_count_allocs && ptr != NULL) {
        g_free_calls++;
    }
    __real_free(ptr);
}

static void alloc_counter_reset(void) {
    g_malloc_calls = 0;
    g_calloc_calls = 0;
    g_free_calls = 0;
    g_count_allocs = true;
}

static void alloc_counter_stop(void) {
    g_count_allocs = false;
}
#endif

typedef struct {
    uint8_t is_compressed;
    uint8_t reserved;
    uint16_t compressed_buff_size;
} TestCompressHeader;

/* Legacy MemoryStreamState pattern used before this optimization, for parity & benchmarking. */
typedef struct {
    uint8_t* data_ptr;
    size_t data_size;
    bool is_source;
} LegacyMemoryStreamState;

static int32_t legacy_memory_stream_io(void* context, uint8_t* ptr, size_t size) {
    LegacyMemoryStreamState* state = (LegacyMemoryStreamState*)context;
    if(size > state->data_size) {
        size = state->data_size;
    }
    if(state->is_source) {
        memcpy(ptr, state->data_ptr, size);
    } else {
        memcpy(state->data_ptr, ptr, size);
    }
    state->data_ptr += size;
    state->data_size -= size;
    return (int32_t)size;
}

static bool legacy_streamed_decode(
    Compress* comp,
    const uint8_t* encoded,
    size_t encoded_size,
    uint8_t* out,
    size_t out_size,
    size_t* res_size) {
    if(encoded_size < sizeof(TestCompressHeader) || !encoded[0]) {
        return false;
    }
    TestCompressHeader header;
    memcpy(&header, encoded, sizeof(header));
    if(encoded_size - sizeof(TestCompressHeader) < header.compressed_buff_size) {
        return false;
    }
    LegacyMemoryStreamState src = {
        .data_ptr = (uint8_t*)&encoded[sizeof(TestCompressHeader)],
        .data_size = header.compressed_buff_size,
        .is_source = true,
    };
    LegacyMemoryStreamState dst = {
        .data_ptr = out,
        .data_size = out_size,
        .is_source = false,
    };
    if(!compress_decode_streamed(
           comp, legacy_memory_stream_io, &src, legacy_memory_stream_io, &dst)) {
        return false;
    }
    *res_size = out_size - dst.data_size;
    return true;
}

static void fill_icon_pattern(uint8_t* buf, size_t size, unsigned variant) {
    uint32_t state = 0x12345678u ^ (variant * 0x9E3779B9u);
    for(size_t i = 0; i < size; i++) {
        switch(variant % 5) {
        case 0:
            /* Sparse 1-bpp UI icon with repeated scanlines */
            buf[i] = (uint8_t)((i % 16 < 6) ? 0x00 : ((i % 4 == 0) ? 0xFF : 0x55));
            break;
        case 1:
            /* Solid runs */
            buf[i] = (uint8_t)((i / 13) % 2 ? 0xFF : 0x00);
            break;
        case 2:
            /* Mixed runs + pseudo-random edges (often >256 B compressed for large icons) */
            state = state * 1664525u + 1013904223u;
            buf[i] = (i % 3 == 0) ? (uint8_t)(state >> 24) : (uint8_t)(i & 0x0F);
            break;
        case 3:
            /* Pseudo-random incompressible payload */
            state = state * 1664525u + 1013904223u;
            buf[i] = (uint8_t)(state >> 24);
            break;
        default:
            /* Periodic stripes */
            buf[i] = (uint8_t)((i * 37u) & 0xF0u);
            break;
        }
    }
}

static void test_parity_and_icon_decode(void) {
    static const size_t sizes[] = {1, 2, 7, 16, 20, 32, 64, 128, 255, 256, 257, 512, 1024, 2048};
    Compress* comp = compress_alloc(CompressTypeHeatshrink, &compress_config_heatshrink_default);
    ASSERT_TRUE(comp != NULL, "compress_alloc failed");

    for(size_t si = 0; si < sizeof(sizes) / sizeof(sizes[0]); si++) {
        const size_t raw_size = sizes[si];
        for(unsigned variant = 0; variant < 5; variant++) {
            uint8_t* raw = malloc(raw_size);
            const size_t enc_cap = raw_size + 64;
            uint8_t* encoded = malloc(enc_cap);
            uint8_t* decoded_direct = malloc(raw_size);
            uint8_t* decoded_ref = malloc(raw_size);

            fill_icon_pattern(raw, raw_size, variant);

            size_t encoded_size = 0;
            ASSERT_TRUE(
                compress_encode(comp, raw, raw_size, encoded, enc_cap, &encoded_size),
                "compress_encode failed");
            ASSERT_TRUE(encoded_size > 0, "encoded_size must be > 0");

            /* 1. Exact-fit compress_decode */
            size_t decoded_size = 0;
            memset(decoded_direct, 0xCC, raw_size);
            ASSERT_TRUE(
                compress_decode(
                    comp, encoded, encoded_size, decoded_direct, raw_size, &decoded_size),
                "exact-fit compress_decode failed");
            ASSERT_TRUE(decoded_size == raw_size, "decoded_size mismatch");
            ASSERT_TRUE(
                memcmp(decoded_direct, raw, raw_size) == 0,
                "direct decode bytes do not match source");

            /* 2. Cross-check against legacy streamed decode when compressed */
            if(encoded[0] == 0x01) {
                size_t ref_size = 0;
                memset(decoded_ref, 0xDD, raw_size);
                ASSERT_TRUE(
                    legacy_streamed_decode(
                        comp, encoded, encoded_size, decoded_ref, raw_size, &ref_size),
                    "legacy_streamed_decode failed");
                ASSERT_TRUE(ref_size == decoded_size, "reference decoded size mismatch");
                ASSERT_TRUE(
                    memcmp(decoded_direct, decoded_ref, raw_size) == 0,
                    "direct decode differs from streamed reference");
            }

            /* 3. compress_icon_decode */
            CompressIcon* icon = compress_icon_alloc(raw_size);
            ASSERT_TRUE(icon != NULL, "compress_icon_alloc failed");
            uint8_t* icon_out = NULL;
            compress_icon_decode(icon, encoded, &icon_out);
            ASSERT_TRUE(icon_out != NULL, "compress_icon_decode returned NULL");
            ASSERT_TRUE(
                memcmp(icon_out, raw, raw_size) == 0, "compress_icon_decode output mismatch");
            if(encoded[0] == 0x00) {
                ASSERT_TRUE(
                    icon_out == &encoded[1],
                    "uncompressed icon must return pointer inside input buffer");
            }
            compress_icon_free(icon);

            free(decoded_ref);
            free(decoded_direct);
            free(encoded);
            free(raw);
        }
    }

    compress_free(comp);
    printf("[PASS] test_parity_and_icon_decode\n");
}

static void test_overflow_and_edge_cases(void) {
    Compress* comp = compress_alloc(CompressTypeHeatshrink, &compress_config_heatshrink_default);
    ASSERT_TRUE(comp != NULL, "compress_alloc failed");

    /* Generate a compressed payload whose compressed stream exceeds 256 bytes (multi-chunk sink) */
    const size_t raw_size = 1024;
    uint8_t* raw = malloc(raw_size);
    uint8_t* encoded = malloc(raw_size + 64);
    fill_icon_pattern(raw, raw_size, 2);

    size_t encoded_size = 0;
    ASSERT_TRUE(
        compress_encode(comp, raw, raw_size, encoded, raw_size + 64, &encoded_size),
        "compress_encode failed");
    ASSERT_TRUE(encoded[0] == 0x01, "expected compressed payload for variant 2");

    /* Overflow rejection with canary bytes: exact - 1, 1, and 0 */
    const size_t small_sizes[] = {raw_size - 1, raw_size / 2, 1, 0};
    for(size_t i = 0; i < sizeof(small_sizes) / sizeof(small_sizes[0]); i++) {
        const size_t cap = small_sizes[i];
        const size_t guard = 16;
        uint8_t* buf = malloc(cap + guard);
        memset(buf, 0xA5, cap + guard);

        size_t res_size = 0xDEADBEEFu;
        ASSERT_TRUE(
            !compress_decode(comp, encoded, encoded_size, buf, cap, &res_size),
            "overflowing compress_decode must fail");
        /* Ensure no bytes were written past cap */
        for(size_t g = 0; g < guard; g++) {
            ASSERT_TRUE(buf[cap + g] == 0xA5, "canary corrupted past data_out_size");
        }
        free(buf);
    }

    /* Uncompressed exact-fit and overflow rejection */
    uint8_t uncomp_in[33];
    uncomp_in[0] = 0x00;
    for(size_t i = 0; i < 32; i++) {
        uncomp_in[1 + i] = (uint8_t)(0x40 + i);
    }
    uint8_t uncomp_out[32];
    size_t uncomp_res = 0;
    ASSERT_TRUE(
        compress_decode(
            comp, uncomp_in, sizeof(uncomp_in), uncomp_out, sizeof(uncomp_out), &uncomp_res),
        "exact-fit uncompressed decode failed");
    ASSERT_TRUE(uncomp_res == 32, "uncompressed size mismatch");
    ASSERT_TRUE(memcmp(uncomp_out, &uncomp_in[1], 32) == 0, "uncompressed bytes mismatch");

    ASSERT_TRUE(
        !compress_decode(comp, uncomp_in, sizeof(uncomp_in), uncomp_out, 31, &uncomp_res),
        "overflowing uncompressed decode must fail");

    /* Zero-length uncompressed payload (1-byte header only) */
    uint8_t empty_uncomp[1] = {0x00};
    uint8_t dummy_out[4] = {0};
    size_t empty_res = 123;
    ASSERT_TRUE(
        compress_decode(comp, empty_uncomp, sizeof(empty_uncomp), dummy_out, 0, &empty_res),
        "zero-length uncompressed decode failed");
    ASSERT_TRUE(empty_res == 0, "zero-length uncompressed result must be 0");

    /* Zero-length input must fail cleanly */
    ASSERT_TRUE(
        !compress_decode(comp, empty_uncomp, 0, dummy_out, sizeof(dummy_out), &empty_res),
        "data_in_size == 0 must fail");

    /* Truncated CompressHeader (< 4 bytes with is_compressed == 1) */
    uint8_t trunc_hdr[3] = {0x01, 0x00, 0x10};
    ASSERT_TRUE(
        !compress_decode(
            comp, trunc_hdr, sizeof(trunc_hdr), dummy_out, sizeof(dummy_out), &empty_res),
        "truncated header must fail");

    /* Truncated compressed body (data_in_size < sizeof(CompressHeader) + compressed_buff_size) */
    ASSERT_TRUE(
        !compress_decode(comp, encoded, encoded_size - 1, raw, raw_size, &empty_res),
        "truncated compressed payload must fail");

    /* Zero-length compressed payload (header->compressed_buff_size == 0) */
    uint8_t zero_comp[4] = {0x01, 0x00, 0x00, 0x00};
    empty_res = 999;
    ASSERT_TRUE(
        compress_decode(comp, zero_comp, sizeof(zero_comp), dummy_out, 0, &empty_res),
        "zero-length compressed payload should succeed with 0 bytes");
    ASSERT_TRUE(empty_res == 0, "zero-length compressed payload must yield 0 bytes");

    /* Unaligned input buffer (offset +1) */
    uint8_t* unaligned = malloc(encoded_size + 1);
    memcpy(unaligned + 1, encoded, encoded_size);
    uint8_t* out_unaligned = malloc(raw_size);
    size_t unaligned_res = 0;
    ASSERT_TRUE(
        compress_decode(comp, unaligned + 1, encoded_size, out_unaligned, raw_size, &unaligned_res),
        "unaligned compress_decode failed");
    ASSERT_TRUE(unaligned_res == raw_size, "unaligned decoded size mismatch");
    ASSERT_TRUE(memcmp(out_unaligned, raw, raw_size) == 0, "unaligned decoded bytes mismatch");

    free(out_unaligned);
    free(unaligned);
    free(encoded);
    free(raw);
    compress_free(comp);
    printf("[PASS] test_overflow_and_edge_cases\n");
}

static void test_validate_and_hardened_icon_decode(void) {
    Compress* comp = compress_alloc(CompressTypeHeatshrink, &compress_config_heatshrink_default);
    ASSERT_TRUE(comp != NULL, "compress_alloc failed");

    CompressIcon* validator = compress_icon_alloc(COMPRESS_ICON_MAX_DECODED_SIZE);
    ASSERT_TRUE(validator != NULL, "compress_icon_alloc failed");

    /* Valid 16x16 (32-byte) compressed and uncompressed frames */
    uint8_t raw_16x16[32];
    fill_icon_pattern(raw_16x16, sizeof(raw_16x16), 0);
    uint8_t enc_16x16[96];
    size_t enc_16x16_size = 0;
    ASSERT_TRUE(
        compress_encode(
            comp, raw_16x16, sizeof(raw_16x16), enc_16x16, sizeof(enc_16x16), &enc_16x16_size),
        "encode 16x16 failed");
    ASSERT_TRUE(enc_16x16[0] == 0x01, "expected compressed 16x16 frame");
    ASSERT_TRUE(
        compress_icon_validate(
            validator, enc_16x16, enc_16x16_size, 16, 16, COMPRESS_ICON_MAX_DECODED_SIZE),
        "valid compressed 16x16 frame must pass validation");

    uint8_t uncomp_16x16[1 + 32];
    uncomp_16x16[0] = 0x00;
    memcpy(&uncomp_16x16[1], raw_16x16, sizeof(raw_16x16));
    ASSERT_TRUE(
        compress_icon_validate(
            validator, uncomp_16x16, sizeof(uncomp_16x16), 16, 16, COMPRESS_ICON_MAX_DECODED_SIZE),
        "valid uncompressed 16x16 frame must pass validation");

    /* Valid 128x64 (1024-byte) compressed and uncompressed frames */
    uint8_t raw_128x64[COMPRESS_ICON_MAX_DECODED_SIZE];
    fill_icon_pattern(raw_128x64, sizeof(raw_128x64), 0);
    uint8_t enc_128x64[COMPRESS_ICON_MAX_DECODED_SIZE + 64];
    size_t enc_128x64_size = 0;
    ASSERT_TRUE(
        compress_encode(
            comp,
            raw_128x64,
            sizeof(raw_128x64),
            enc_128x64,
            sizeof(enc_128x64),
            &enc_128x64_size),
        "encode 128x64 failed");
    ASSERT_TRUE(
        compress_icon_validate(
            validator, enc_128x64, enc_128x64_size, 128, 64, COMPRESS_ICON_MAX_DECODED_SIZE),
        "valid compressed 128x64 frame must pass validation");

    uint8_t uncomp_128x64[1 + COMPRESS_ICON_MAX_DECODED_SIZE];
    uncomp_128x64[0] = 0x00;
    memcpy(&uncomp_128x64[1], raw_128x64, sizeof(raw_128x64));
    ASSERT_TRUE(
        compress_icon_validate(
            validator,
            uncomp_128x64,
            sizeof(uncomp_128x64),
            128,
            64,
            COMPRESS_ICON_MAX_DECODED_SIZE),
        "valid uncompressed 128x64 frame must pass validation");

    /* Malformed: 4-byte frame claiming compressed_buff_size = 65535 (exact CWE-125 PoC) */
    uint8_t* poc_frame = malloc(4);
    poc_frame[0] = 0x01;
    poc_frame[1] = 0x00;
    poc_frame[2] = 0xFF;
    poc_frame[3] = 0xFF;
    ASSERT_TRUE(
        !compress_icon_validate(validator, poc_frame, 4, 16, 16, COMPRESS_ICON_MAX_DECODED_SIZE),
        "oversized compressed_buff_size must be rejected without over-read");
    free(poc_frame);

    /* Malformed: 3-byte truncated compressed header */
    uint8_t* trunc_hdr = malloc(3);
    trunc_hdr[0] = 0x01;
    trunc_hdr[1] = 0x00;
    trunc_hdr[2] = 0x00;
    ASSERT_TRUE(
        !compress_icon_validate(validator, trunc_hdr, 3, 16, 16, COMPRESS_ICON_MAX_DECODED_SIZE),
        "3-byte truncated compressed frame must be rejected");
    free(trunc_hdr);

    /* Malformed: 1-byte truncated uncompressed frame for 128x64 */
    uint8_t* trunc_uncomp = malloc(1);
    trunc_uncomp[0] = 0x00;
    ASSERT_TRUE(
        !compress_icon_validate(
            validator, trunc_uncomp, 1, 128, 64, COMPRESS_ICON_MAX_DECODED_SIZE),
        "1-byte uncompressed frame must be rejected");
    free(trunc_uncomp);

    /* Malformed: uncompressed frame 1 byte short */
    ASSERT_TRUE(
        !compress_icon_validate(
            validator,
            uncomp_16x16,
            sizeof(uncomp_16x16) - 1,
            16,
            16,
            COMPRESS_ICON_MAX_DECODED_SIZE),
        "uncompressed frame 1 byte short must be rejected");

    /* Malformed: zero-length compressed payload */
    const uint8_t zero_comp[4] = {0x01, 0x00, 0x00, 0x00};
    ASSERT_TRUE(
        !compress_icon_validate(
            validator, zero_comp, sizeof(zero_comp), 16, 16, COMPRESS_ICON_MAX_DECODED_SIZE),
        "zero-length compressed frame must be rejected when bitmap bytes > 0");

    /* Malformed: compressed payload decodes to fewer bytes than width x height expects */
    ASSERT_TRUE(
        !compress_icon_validate(
            validator, enc_16x16, enc_16x16_size, 128, 64, COMPRESS_ICON_MAX_DECODED_SIZE),
        "under-decoded compressed frame must be rejected");

    /* Malformed: compressed payload decodes to > max_decoded_size (2048 > 1024) */
    uint8_t raw_2048[2048];
    fill_icon_pattern(raw_2048, sizeof(raw_2048), 0);
    uint8_t enc_2048[2048 + 64];
    size_t enc_2048_size = 0;
    ASSERT_TRUE(
        compress_encode(comp, raw_2048, sizeof(raw_2048), enc_2048, sizeof(enc_2048), &enc_2048_size),
        "encode 2048 failed");
    ASSERT_TRUE(enc_2048[0] == 0x01, "expected compressed 2048 payload");
    ASSERT_TRUE(
        !compress_icon_validate(
            validator, enc_2048, enc_2048_size, 128, 64, COMPRESS_ICON_MAX_DECODED_SIZE),
        "oversized decompressed payload must be rejected");

    /* Malformed: dimensions requiring > max_decoded_size */
    ASSERT_TRUE(
        !compress_icon_validate(
            validator, enc_128x64, enc_128x64_size, 129, 64, COMPRESS_ICON_MAX_DECODED_SIZE),
        "dimensions exceeding max_decoded_size must be rejected");
    ASSERT_TRUE(
        !compress_icon_validate(
            validator,
            enc_128x64,
            enc_128x64_size,
            UINT16_MAX,
            UINT16_MAX,
            COMPRESS_ICON_MAX_DECODED_SIZE),
        "UINT16_MAX dimensions must be rejected");

    /* Invalid arguments */
    ASSERT_TRUE(
        !compress_icon_validate(
            NULL, enc_16x16, enc_16x16_size, 16, 16, COMPRESS_ICON_MAX_DECODED_SIZE),
        "NULL instance must be rejected");
    ASSERT_TRUE(
        !compress_icon_validate(
            validator, NULL, enc_16x16_size, 16, 16, COMPRESS_ICON_MAX_DECODED_SIZE),
        "NULL frame must be rejected");
    ASSERT_TRUE(
        !compress_icon_validate(validator, enc_16x16, 0, 16, 16, COMPRESS_ICON_MAX_DECODED_SIZE),
        "zero frame_size must be rejected");
    ASSERT_TRUE(
        !compress_icon_validate(
            validator, enc_16x16, enc_16x16_size, 0, 16, COMPRESS_ICON_MAX_DECODED_SIZE),
        "zero width must be rejected");
    ASSERT_TRUE(
        !compress_icon_validate(
            validator, enc_16x16, enc_16x16_size, 16, 0, COMPRESS_ICON_MAX_DECODED_SIZE),
        "zero height must be rejected");

    /* Hardened compress_icon_decode(): overflowing payload must set *output = NULL without abort */
    uint8_t* decoded_out = (uint8_t*)0x1;
    compress_icon_decode(validator, enc_2048, &decoded_out);
    ASSERT_TRUE(
        decoded_out == NULL, "compress_icon_decode must set *output = NULL on decode failure");

    /* Decoder remains healthy and reusable for valid icons after a failed decode */
    compress_icon_decode(validator, enc_128x64, &decoded_out);
    ASSERT_TRUE(decoded_out != NULL, "subsequent valid compress_icon_decode failed");
    ASSERT_TRUE(
        memcmp(decoded_out, raw_128x64, sizeof(raw_128x64)) == 0,
        "subsequent valid compress_icon_decode output mismatch");

    compress_icon_free(validator);
    compress_free(comp);
    printf("[PASS] test_validate_and_hardened_icon_decode\n");
}

#ifdef WRAP_ALLOCATORS
static void test_zero_heap_allocations(void) {
    const size_t raw_size = 1024;
    uint8_t* raw = malloc(raw_size);
    uint8_t* encoded = malloc(raw_size + 64);
    uint8_t* decoded = malloc(raw_size);
    fill_icon_pattern(raw, raw_size, 0);

    Compress* comp = compress_alloc(CompressTypeHeatshrink, &compress_config_heatshrink_default);
    size_t encoded_size = 0;
    ASSERT_TRUE(
        compress_encode(comp, raw, raw_size, encoded, raw_size + 64, &encoded_size),
        "compress_encode failed");
    ASSERT_TRUE(encoded[0] == 0x01, "expected compressed icon");

    /* Warm up lazy decoder allocation in Compress once before counting */
    size_t decoded_size = 0;
    ASSERT_TRUE(
        compress_decode(comp, encoded, encoded_size, decoded, raw_size, &decoded_size),
        "warmup compress_decode failed");

    CompressIcon* icon = compress_icon_alloc(raw_size);

    /* Verify compress_icon_decode performs zero malloc/calloc/free calls */
    alloc_counter_reset();
    for(int i = 0; i < 100; i++) {
        uint8_t* out = NULL;
        compress_icon_decode(icon, encoded, &out);
        ASSERT_TRUE(out != NULL && out[0] == raw[0], "icon decode mismatch");
    }
    alloc_counter_stop();
    ASSERT_TRUE(
        g_malloc_calls == 0 && g_calloc_calls == 0 && g_free_calls == 0,
        "compress_icon_decode must perform zero heap allocations/frees");

    /* Verify compress_icon_validate performs zero malloc/calloc/free calls */
    alloc_counter_reset();
    for(int i = 0; i < 100; i++) {
        ASSERT_TRUE(
            compress_icon_validate(icon, encoded, encoded_size, 128, 64, raw_size),
            "compress_icon_validate failed");
    }
    alloc_counter_stop();
    ASSERT_TRUE(
        g_malloc_calls == 0 && g_calloc_calls == 0 && g_free_calls == 0,
        "compress_icon_validate must perform zero heap allocations/frees");

    /* Verify compress_decode performs zero malloc/calloc/free calls */
    alloc_counter_reset();
    for(int i = 0; i < 100; i++) {
        ASSERT_TRUE(
            compress_decode(comp, encoded, encoded_size, decoded, raw_size, &decoded_size),
            "compress_decode failed");
    }
    alloc_counter_stop();
    ASSERT_TRUE(
        g_malloc_calls == 0 && g_calloc_calls == 0 && g_free_calls == 0,
        "compress_decode must perform zero heap allocations/frees");

    /* Sanity check: legacy streamed path DOES allocate/free 2 work buffers per call */
    alloc_counter_reset();
    ASSERT_TRUE(
        legacy_streamed_decode(comp, encoded, encoded_size, decoded, raw_size, &decoded_size),
        "legacy_streamed_decode failed");
    alloc_counter_stop();
    ASSERT_TRUE(
        (g_malloc_calls + g_calloc_calls) >= 2 && g_free_calls >= 2,
        "allocator wrap sanity check failed (streamed decode should allocate 2 buffers)");

    compress_icon_free(icon);
    compress_free(comp);
    free(decoded);
    free(encoded);
    free(raw);
    printf("[PASS] test_zero_heap_allocations (0 malloc, 0 calloc, 0 free across 200 decodes)\n");
}
#endif

static uint64_t monotonic_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static void run_benchmark(void) {
    static const struct {
        const char* label;
        size_t size;
        int iters;
    } cases[] = {
        {"status_icon_20B", 20, 200000},
        {"menu_icon_64B", 64, 200000},
        {"banner_256B", 256, 100000},
        {"frame_1024B", 1024, 50000},
    };

    Compress* comp = compress_alloc(CompressTypeHeatshrink, &compress_config_heatshrink_default);
    printf("\nBenchmark (legacy MemoryStreamState+streamed vs direct in-memory decode):\n");
    printf("%-18s %8s %12s %12s %10s\n", "case", "comp_B", "before(ns)", "after(ns)", "speedup");

    for(size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        const size_t raw_size = cases[i].size;
        const int iters = cases[i].iters;
        uint8_t* raw = malloc(raw_size);
        uint8_t* encoded = malloc(raw_size + 64);
        uint8_t* out = malloc(raw_size);
        fill_icon_pattern(raw, raw_size, 0);

        size_t encoded_size = 0;
        ASSERT_TRUE(
            compress_encode(comp, raw, raw_size, encoded, raw_size + 64, &encoded_size),
            "bench encode failed");
        ASSERT_TRUE(encoded[0] == 0x01, "bench payload must be compressed");

        CompressIcon* icon = compress_icon_alloc(raw_size);
        size_t res_size = 0;
        uint8_t* icon_out = NULL;
        volatile uint8_t sink = 0;

        /* Warmup */
        ASSERT_TRUE(
            legacy_streamed_decode(comp, encoded, encoded_size, out, raw_size, &res_size),
            "bench warmup failed");
        compress_icon_decode(icon, encoded, &icon_out);

        uint64_t t0 = monotonic_ns();
        for(int k = 0; k < iters; k++) {
            legacy_streamed_decode(comp, encoded, encoded_size, out, raw_size, &res_size);
            sink ^= out[0];
        }
        uint64_t t1 = monotonic_ns();

        uint64_t t2 = monotonic_ns();
        for(int k = 0; k < iters; k++) {
            compress_icon_decode(icon, encoded, &icon_out);
            sink ^= icon_out[0];
        }
        uint64_t t3 = monotonic_ns();
        (void)sink;

        const double before_ns = (double)(t1 - t0) / (double)iters;
        const double after_ns = (double)(t3 - t2) / (double)iters;
        const double speedup = before_ns / after_ns;
        printf(
            "%-18s %8zu %12.1f %12.1f %9.2fx\n",
            cases[i].label,
            encoded_size,
            before_ns,
            after_ns,
            speedup);

        compress_icon_free(icon);
        free(out);
        free(encoded);
        free(raw);
    }

    compress_free(comp);
}

int main(int argc, char** argv) {
    test_parity_and_icon_decode();
    test_overflow_and_edge_cases();
    test_validate_and_hardened_icon_decode();
#ifdef WRAP_ALLOCATORS
    test_zero_heap_allocations();
#endif
    if(argc > 1 && strcmp(argv[1], "--bench") == 0) {
        run_benchmark();
    }
    printf("All compress_icon host tests passed!\n");
    return 0;
}
