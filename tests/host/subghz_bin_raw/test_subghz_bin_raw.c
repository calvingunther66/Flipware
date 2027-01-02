#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <furi.h>
#include <furi_hal.h>
#include <lib/flipper_format/flipper_format.h>
#include <lib/toolbox/stream/stream.h>
#include <lib/subghz/blocks/encoder.h>
#include <lib/subghz/protocols/bin_raw.h>
#include <lib/subghz/protocols/public_api.h>

/* ---- Host shims for firmware symbols referenced by bin_raw.c / flipper_format.c ---- */

static size_t g_max_free_block = 65536;

size_t memmgr_heap_get_max_free_block(void) {
    return g_max_free_block;
}

size_t memmgr_get_free_heap(void) {
    return g_max_free_block;
}

int32_t furi_hal_subghz_get_rolling_counter_mult(void) {
    return 1;
}

int32_t furi_kernel_lock(void) {
    return 0;
}

int32_t furi_kernel_unlock(void) {
    return 0;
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

/* ---- Optional linker-wrapped allocator tracking for 8.5 KB buffer checks ---- */

#ifdef WRAP_ALLOCATORS
extern void* __real_calloc(size_t nmemb, size_t size);
extern void __real_free(void* ptr);

#define MAX_TRACKED_ALLOCS 64

typedef struct {
    void* ptr;
    size_t size;
} TrackedAlloc;

static TrackedAlloc g_tracked[MAX_TRACKED_ALLOCS];
static bool g_track_enabled = false;
static size_t g_live_bytes = 0;
static size_t g_alloc_count = 0;
static size_t g_free_count = 0;

static void track_reset(bool enabled) {
    memset(g_tracked, 0, sizeof(g_tracked));
    g_track_enabled = enabled;
    g_live_bytes = 0;
    g_alloc_count = 0;
    g_free_count = 0;
}

void* __wrap_calloc(size_t nmemb, size_t size) {
    void* ptr = __real_calloc(nmemb, size);
    if(g_track_enabled && ptr) {
        size_t total = nmemb * size;
        for(size_t i = 0; i < MAX_TRACKED_ALLOCS; i++) {
            if(g_tracked[i].ptr == NULL) {
                g_tracked[i].ptr = ptr;
                g_tracked[i].size = total;
                g_live_bytes += total;
                g_alloc_count++;
                break;
            }
        }
    }
    return ptr;
}

void __wrap_free(void* ptr) {
    if(g_track_enabled && ptr) {
        for(size_t i = 0; i < MAX_TRACKED_ALLOCS; i++) {
            if(g_tracked[i].ptr == ptr) {
                g_live_bytes -= g_tracked[i].size;
                g_tracked[i].ptr = NULL;
                g_tracked[i].size = 0;
                g_free_count++;
                break;
            }
        }
    }
    __real_free(ptr);
}
#endif

/* ---- Helpers to construct BinRAW FlipperFormat payloads ---- */

static FlipperFormat* build_bin_raw_format(
    uint32_t te,
    const uint8_t* data,
    size_t data_bytes,
    uint32_t bit_count,
    uint32_t repeat) {
    FlipperFormat* ff = flipper_format_string_alloc();
    assert(ff != NULL);
    assert(flipper_format_write_uint32(ff, "Bit", &bit_count, 1));
    assert(flipper_format_write_uint32(ff, "TE", &te, 1));
    if(bit_count > 0 && data_bytes > 0) {
        assert(flipper_format_write_uint32(ff, "Bit_RAW", &bit_count, 1));
        assert(flipper_format_write_hex(ff, "Data_RAW", data, (uint16_t)data_bytes));
    }
    if(repeat > 0) {
        assert(flipper_format_write_uint32(ff, "Repeat", &repeat, 1));
    }
    return ff;
}

/* ---- Tests for subghz_protocol_blocks_get_upload_from_bit_array ---- */

static void test_encoder_bounds_zero_and_single(void) {
    uint8_t data[2] = {0x80, 0x01};
    LevelDuration upload[2];
    const LevelDuration sentinel = level_duration_make(true, 0x12345);
    upload[0] = sentinel;
    upload[1] = sentinel;

    /* count_bit_data_array == 0 -> returns 0 without writing */
    assert(
        subghz_protocol_blocks_get_upload_from_bit_array(
            data, 0, upload, 2, 100, SubGhzProtocolBlockAlignBitLeft) == 0);
    assert(upload[0].duration == sentinel.duration);

    /* max_size_upload == 0 -> returns 0 without writing */
    assert(
        subghz_protocol_blocks_get_upload_from_bit_array(
            data, 8, upload, 0, 100, SubGhzProtocolBlockAlignBitLeft) == 0);
    assert(upload[0].duration == sentinel.duration);

    /* Single bit left-aligned (MSB = 1) with exact capacity 1 */
    assert(
        subghz_protocol_blocks_get_upload_from_bit_array(
            &data[0], 1, upload, 1, 250, SubGhzProtocolBlockAlignBitLeft) == 1);
    assert(level_duration_get_level(upload[0]) == true);
    assert(level_duration_get_duration(upload[0]) == 250);
    assert(upload[1].duration == sentinel.duration);

    /* Single bit right-aligned (LSB = 1) with exact capacity 1 */
    assert(
        subghz_protocol_blocks_get_upload_from_bit_array(
            &data[1], 1, upload, 1, 300, SubGhzProtocolBlockAlignBitRight) == 1);
    assert(level_duration_get_level(upload[0]) == true);
    assert(level_duration_get_duration(upload[0]) == 300);
}

static void test_encoder_bounds_exact_fit_and_overflow(void) {
    /* 0xAA = 10101010 -> 8 alternating runs */
    uint8_t alt[1] = {0xAA};

    /* Exact fit: 8 entries in an 8-entry heap buffer (ASan checks exact bounds) */
    LevelDuration* exact = malloc(8 * sizeof(LevelDuration));
    assert(exact != NULL);
    size_t n = subghz_protocol_blocks_get_upload_from_bit_array(
        alt, 8, exact, 8, 100, SubGhzProtocolBlockAlignBitLeft);
    assert(n == 8);
    for(size_t i = 0; i < 8; i++) {
        assert(level_duration_get_level(exact[i]) == ((i % 2) == 0));
        assert(level_duration_get_duration(exact[i]) == 100);
    }
    free(exact);

    /* Overflow at final write: 8 runs into 7-entry heap buffer -> must return 0 without OOB */
    LevelDuration* short_by_one = malloc(7 * sizeof(LevelDuration));
    assert(short_by_one != NULL);
    assert(
        subghz_protocol_blocks_get_upload_from_bit_array(
            alt, 8, short_by_one, 7, 100, SubGhzProtocolBlockAlignBitLeft) == 0);
    free(short_by_one);

    /* Overflow inside loop: 8 runs into 3-entry heap buffer -> must return 0 without OOB */
    LevelDuration* very_short = malloc(3 * sizeof(LevelDuration));
    assert(very_short != NULL);
    assert(
        subghz_protocol_blocks_get_upload_from_bit_array(
            alt, 8, very_short, 3, 100, SubGhzProtocolBlockAlignBitLeft) == 0);
    free(very_short);

    /* Right-aligned 5 alternating bits: 0b00010101 -> 5 runs */
    uint8_t right5[1] = {0x15};
    LevelDuration* r5 = malloc(5 * sizeof(LevelDuration));
    assert(r5 != NULL);
    assert(
        subghz_protocol_blocks_get_upload_from_bit_array(
            right5, 5, r5, 5, 150, SubGhzProtocolBlockAlignBitRight) == 5);
    for(size_t i = 0; i < 5; i++) {
        assert(level_duration_get_level(r5[i]) == ((i % 2) == 0));
        assert(level_duration_get_duration(r5[i]) == 150);
    }
    free(r5);

    LevelDuration* r4 = malloc(4 * sizeof(LevelDuration));
    assert(r4 != NULL);
    assert(
        subghz_protocol_blocks_get_upload_from_bit_array(
            right5, 5, r4, 4, 150, SubGhzProtocolBlockAlignBitRight) == 0);
    free(r4);
}

/* ---- Tests for BinRAW encoder capacity, overflow rejection, and reload ---- */

static void test_bin_raw_encoder_exact_fit_and_overflow(void) {
    void* enc = subghz_protocol_encoder_bin_raw_alloc(NULL);
    assert(enc != NULL);

    /* Exact fit: 320 bytes of 0xAA = 2560 alternating bits = 2560 upload levels */
    uint8_t buf_exact[320];
    memset(buf_exact, 0xAA, sizeof(buf_exact));
    FlipperFormat* ff_exact = build_bin_raw_format(200, buf_exact, sizeof(buf_exact), 2560, 1);
    assert(subghz_protocol_encoder_bin_raw_deserialize(enc, ff_exact) == SubGhzProtocolStatusOk);
    for(size_t i = 0; i < 2560; i++) {
        LevelDuration ld = subghz_protocol_encoder_bin_raw_yield(enc);
        assert(!level_duration_is_reset(ld));
        assert(level_duration_get_level(ld) == ((i % 2) == 0));
        assert(level_duration_get_duration(ld) == 200);
    }
    /* Repeat == 1 finished -> next yield is reset */
    assert(level_duration_is_reset(subghz_protocol_encoder_bin_raw_yield(enc)));
    flipper_format_free(ff_exact);

    /* Overflow by 1 transition: 2561 alternating bits in 321 bytes (right-aligned: 7 leading pad bits) */
    uint8_t buf_over1[321];
    /* Right-aligned 2561 bits = 7 pad bits + 2561 bits = 2568 bits (321 bytes).
     * Bit 0 of payload is LSB of byte 0 (0x01), followed by 320 bytes of 0x55 (01010101)
     * so every adjacent bit alternates -> 2561 runs! */
    buf_over1[0] = 0x01;
    memset(buf_over1 + 1, 0x55, 320);
    FlipperFormat* ff_over1 = build_bin_raw_format(200, buf_over1, sizeof(buf_over1), 2561, 1);
    assert(
        subghz_protocol_encoder_bin_raw_deserialize(enc, ff_over1) ==
        SubGhzProtocolStatusErrorEncoderGetUpload);
    assert(level_duration_is_reset(subghz_protocol_encoder_bin_raw_yield(enc)));
    flipper_format_free(ff_over1);

    /* Large overflow: 512 bytes of 0xAA = 4096 transitions */
    uint8_t buf_big[512];
    memset(buf_big, 0xAA, sizeof(buf_big));
    FlipperFormat* ff_big = build_bin_raw_format(200, buf_big, sizeof(buf_big), 4096, 1);
    assert(
        subghz_protocol_encoder_bin_raw_deserialize(enc, ff_big) ==
        SubGhzProtocolStatusErrorEncoderGetUpload);
    assert(level_duration_is_reset(subghz_protocol_encoder_bin_raw_yield(enc)));
    flipper_format_free(ff_big);

    /* Empty signal (no Bit_RAW / Data_RAW) -> rejected cleanly */
    FlipperFormat* ff_empty = build_bin_raw_format(200, NULL, 0, 0, 1);
    assert(
        subghz_protocol_encoder_bin_raw_deserialize(enc, ff_empty) ==
        SubGhzProtocolStatusErrorEncoderGetUpload);
    flipper_format_free(ff_empty);

    subghz_protocol_encoder_bin_raw_free(enc);
}

static void test_bin_raw_encoder_reload_longer_after_shorter(void) {
    void* enc = subghz_protocol_encoder_bin_raw_alloc(NULL);
    assert(enc != NULL);

    /* 1. Load a very short signal: 0xF0 = 2 runs (high 4*TE, low 4*TE) */
    uint8_t short_data[1] = {0xF0};
    FlipperFormat* ff_short = build_bin_raw_format(100, short_data, sizeof(short_data), 8, 2);
    assert(subghz_protocol_encoder_bin_raw_deserialize(enc, ff_short) == SubGhzProtocolStatusOk);

    /* Advance encoder.front to 1 (mid-playback) */
    LevelDuration first = subghz_protocol_encoder_bin_raw_yield(enc);
    assert(level_duration_get_level(first) == true);
    assert(level_duration_get_duration(first) == 400);
    flipper_format_free(ff_short);

    /* 2. Reload a much longer signal (320 bytes of 0xAA = 2560 runs) on the SAME encoder.
     * Previously encoder.size_upload shrank to 2, causing this reload to overflow/fail. */
    uint8_t long_data[320];
    memset(long_data, 0xAA, sizeof(long_data));
    FlipperFormat* ff_long = build_bin_raw_format(250, long_data, sizeof(long_data), 2560, 1);
    assert(subghz_protocol_encoder_bin_raw_deserialize(enc, ff_long) == SubGhzProtocolStatusOk);

    /* Verify playback restarts at index 0 (front was reset to 0) and yields all 2560 runs */
    for(size_t i = 0; i < 2560; i++) {
        LevelDuration ld = subghz_protocol_encoder_bin_raw_yield(enc);
        assert(!level_duration_is_reset(ld));
        assert(level_duration_get_level(ld) == ((i % 2) == 0));
        assert(level_duration_get_duration(ld) == 250);
    }
    assert(level_duration_is_reset(subghz_protocol_encoder_bin_raw_yield(enc)));
    flipper_format_free(ff_long);

    subghz_protocol_encoder_bin_raw_free(enc);
}

/* ---- Tests for BinRAW decoder 8.5 KB buffer release & lazy re-allocation ---- */

static void test_bin_raw_decoder_free_and_realloc_buffers(void) {
    g_max_free_block = 65536;
    SubGhzProtocolDecoderBinRAW* dec = subghz_protocol_decoder_bin_raw_alloc(NULL);
    assert(dec != NULL);

    /* Freeing before any feed is a safe no-op */
    subghz_protocol_decoder_bin_raw_free_buffers(dec);

#ifdef WRAP_ALLOCATORS
    track_reset(true);
#endif

    /* Drive RSSI to transition into BinRAWDecoderStepWrite, then feed pulses -> allocates 8.5 KB */
    subghz_protocol_decoder_bin_raw_data_input_rssi(dec, -100.0f);
    subghz_protocol_decoder_bin_raw_data_input_rssi(dec, -50.0f);
    subghz_protocol_decoder_bin_raw_feed(dec, true, 300);
    subghz_protocol_decoder_bin_raw_feed(dec, false, 300);

#ifdef WRAP_ALLOCATORS
    /* 2048 * sizeof(int32_t) + 512 * sizeof(uint8_t) = 8192 + 512 = 8704 bytes */
    assert(g_alloc_count == 2);
    assert(g_live_bytes == 8704);
#endif

    /* Turning BinRAW off frees both capture buffers immediately */
    subghz_protocol_decoder_bin_raw_free_buffers(dec);

#ifdef WRAP_ALLOCATORS
    assert(g_free_count == 2);
    assert(g_live_bytes == 0);
#endif

    /* Calling free_buffers again is idempotent */
    subghz_protocol_decoder_bin_raw_free_buffers(dec);
#ifdef WRAP_ALLOCATORS
    assert(g_free_count == 2);
    assert(g_live_bytes == 0);
#endif

    /* RSSI ticks while buffers are NULL must remain safe and allocate nothing */
    subghz_protocol_decoder_bin_raw_data_input_rssi(dec, -100.0f);
    subghz_protocol_decoder_bin_raw_data_input_rssi(dec, -40.0f);
    subghz_protocol_decoder_bin_raw_data_input_rssi(dec, -100.0f);
#ifdef WRAP_ALLOCATORS
    assert(g_alloc_count == 2);
    assert(g_live_bytes == 0);
#endif

    /* Low-heap condition: feed does not allocate or crash */
    g_max_free_block = 512;
    subghz_protocol_decoder_bin_raw_data_input_rssi(dec, -40.0f);
    subghz_protocol_decoder_bin_raw_feed(dec, true, 300);
#ifdef WRAP_ALLOCATORS
    assert(g_alloc_count == 2);
    assert(g_live_bytes == 0);
#endif

    /* Turning BinRAW back on with sufficient heap lazily re-allocates the 8.5 KB buffers */
    g_max_free_block = 65536;
    subghz_protocol_decoder_bin_raw_feed(dec, true, 300);
    subghz_protocol_decoder_bin_raw_feed(dec, false, 300);
#ifdef WRAP_ALLOCATORS
    assert(g_alloc_count == 4);
    assert(g_live_bytes == 8704);
    track_reset(false);
#endif

    subghz_protocol_decoder_bin_raw_free(dec);
}

/* ---- Tests for the analysis of a capture with uneven or long pauses ---- */

static size_t g_found = 0;

static void test_found_callback(SubGhzProtocolDecoderBase* base, void* context) {
    UNUSED(base);
    UNUSED(context);
    g_found++;
}

/* Feeds pulses of 300 and 600 us, with the given pauses before pulse 0, 20, 40, ... */
static size_t feed_with_pauses(const uint32_t* pauses, size_t pause_count) {
    g_max_free_block = 65536;
    g_found = 0;
    SubGhzProtocolDecoderBinRAW* dec = subghz_protocol_decoder_bin_raw_alloc(NULL);
    assert(dec != NULL);
    subghz_protocol_decoder_base_set_decoder_callback(
        (SubGhzProtocolDecoderBase*)dec, test_found_callback, NULL);

    subghz_protocol_decoder_bin_raw_data_input_rssi(dec, -100.0f);
    subghz_protocol_decoder_bin_raw_data_input_rssi(dec, -50.0f);
    for(size_t i = 0; i < 300; i++) {
        if((i % 20) == 0 && (i / 20) < pause_count) {
            subghz_protocol_decoder_bin_raw_feed(dec, false, pauses[i / 20]);
        } else {
            subghz_protocol_decoder_bin_raw_feed(dec, (i % 2) != 0, (i % 3) ? 300 : 600);
        }
    }
    /* The signal ends: the capture is analyzed */
    subghz_protocol_decoder_bin_raw_data_input_rssi(dec, -100.0f);
    subghz_protocol_decoder_bin_raw_free(dec);
    return g_found;
}

static void test_bin_raw_decoder_uneven_pauses(void) {
    /* Averaged, these are more than 20 % away from every pause but the first one, and nothing
     * comes before that one. The analysis went on from index 65535 (#712) */
    const uint32_t uneven[] = {10000, 12450, 12450};
    assert(feed_with_pauses(uneven, 3) == 0);

    /* Even pauses are found */
    const uint32_t even[] = {
        10000, 10000, 10000, 10000, 10000, 10000, 10000, 10000, 10000, 10000, 10000, 10000, 10000};
    assert(feed_with_pauses(even, 13) == 1);

    /* So are pauses whose tolerance of 20 % does not fit in 16 bits */
    const uint32_t wide[] = {
        330000,
        360000,
        340000,
        350000,
        330000,
        360000,
        340000,
        350000,
        330000,
        360000,
        340000,
        350000,
        330000};
    assert(feed_with_pauses(wide, 13) == 1);
}

int main(void) {
    test_encoder_bounds_zero_and_single();
    test_encoder_bounds_exact_fit_and_overflow();
    test_bin_raw_encoder_exact_fit_and_overflow();
    test_bin_raw_encoder_reload_longer_after_shorter();
    test_bin_raw_decoder_free_and_realloc_buffers();
    test_bin_raw_decoder_uneven_pauses();

#ifdef WRAP_ALLOCATORS
    printf("subghz_bin_raw host tests passed (wrap + 8.5 KB buffer lifecycle verified)\n");
#else
    printf("subghz_bin_raw host tests passed (ASan + UBSan verified)\n");
#endif
    return 0;
}
