#define _POSIX_C_SOURCE 200809L

#include <applications/main/subghz/subghz_history.h>
#include <applications/main/subghz/helpers/subghz_receiver_row.h>
#include <lib/subghz/receiver.h>

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* ---- Controllable Furi / HAL / FlipperFormat stubs ---- */

struct FlipperFormat {
    uint32_t dummy;
};

static size_t g_free_heap = 1024 * 1024;
static size_t g_max_free_block = SIZE_MAX;
static uint32_t g_tick = 1000;
static uint32_t g_rtc_sec = 0;
static size_t g_live_flipper_formats = 0;
static int g_rpc_open_count = 0;

void furi_hal_rtc_get_datetime(DateTime* datetime) {
    memset(datetime, 0, sizeof(*datetime));
    uint32_t s = g_rtc_sec++;
    datetime->hour = (uint8_t)((s / 3600) % 24);
    datetime->minute = (uint8_t)((s / 60) % 60);
    datetime->second = (uint8_t)(s % 60);
}

size_t memmgr_get_free_heap(void) {
    return g_free_heap;
}

size_t memmgr_heap_get_max_free_block(void) {
    return g_max_free_block;
}

void* furi_record_open(const char* name) {
    (void)name;
    g_rpc_open_count++;
    return (void*)0x1;
}

void furi_record_close(const char* name) {
    (void)name;
    g_rpc_open_count--;
}

uint32_t furi_get_tick(void) {
    return g_tick;
}

FlipperFormat* flipper_format_string_alloc(void) {
    FlipperFormat* ff = malloc(sizeof(FlipperFormat));
    assert(ff != NULL);
    g_live_flipper_formats++;
    return ff;
}

void flipper_format_free(FlipperFormat* flipper_format) {
    if(flipper_format) {
        assert(g_live_flipper_formats > 0);
        g_live_flipper_formats--;
        free(flipper_format);
    }
}

bool flipper_format_rewind(FlipperFormat* flipper_format) {
    (void)flipper_format;
    return true;
}

bool flipper_format_read_string(FlipperFormat* flipper_format, const char* key, FuriString* data) {
    (void)flipper_format;
    (void)key;
    furi_string_set(data, "MockProto");
    return true;
}

bool flipper_format_read_hex(
    FlipperFormat* flipper_format,
    const char* key,
    uint8_t* data,
    const uint32_t data_size) {
    (void)flipper_format;
    (void)key;
    memset(data, 0, data_size);
    return true;
}

void subghz_receiver_row_format_item(FuriString* out, const char* protocol_name, uint64_t key_data) {
    furi_string_printf(out, "%s %08llX", protocol_name, (unsigned long long)key_data);
}

/* ---- Mock SubGhzProtocolDecoderBase ---- */

typedef struct {
    SubGhzProtocolDecoderBase base;
    uint32_t hash;
    char label[32];
} MockDecoder;

static void mock_get_string_brief(void* context, FuriString* output) {
    MockDecoder* dec = context;
    furi_string_set(output, dec->label);
}

static SubGhzProtocolStatus
    mock_serialize(void* context, FlipperFormat* flipper_format, SubGhzRadioPreset* preset) {
    (void)context;
    (void)flipper_format;
    (void)preset;
    return SubGhzProtocolStatusOk;
}

static const SubGhzProtocolDecoder mock_decoder_vtable = {
    .alloc = NULL,
    .free = NULL,
    .feed = NULL,
    .reset = NULL,
    .get_hash_data = NULL,
    .get_hash_data_long = NULL,
    .serialize = mock_serialize,
    .deserialize = NULL,
    .get_string = NULL,
    .get_string_brief = mock_get_string_brief,
};

static const SubGhzProtocol mock_proto_a = {
    .name = "ProtoA",
    .type = SubGhzProtocolTypeStatic,
    .flag = SubGhzProtocolFlag_Decodable,
    .decoder = &mock_decoder_vtable,
};

static const SubGhzProtocol mock_proto_b = {
    .name = "ProtoB",
    .type = SubGhzProtocolTypeDynamic,
    .flag = SubGhzProtocolFlag_Decodable,
    .decoder = &mock_decoder_vtable,
};

uint32_t subghz_protocol_decoder_base_get_hash_data_long(SubGhzProtocolDecoderBase* decoder_base) {
    MockDecoder* dec = (MockDecoder*)decoder_base;
    return dec->hash;
}

SubGhzProtocolStatus subghz_protocol_decoder_base_serialize(
    SubGhzProtocolDecoderBase* decoder_base,
    FlipperFormat* flipper_format,
    SubGhzRadioPreset* preset) {
    (void)decoder_base;
    (void)flipper_format;
    (void)preset;
    return SubGhzProtocolStatusOk;
}

static void add_mock_item(
    SubGhzHistory* history,
    const SubGhzProtocol* protocol,
    uint32_t hash,
    const char* label) {
    MockDecoder dec;
    memset(&dec, 0, sizeof(dec));
    dec.base.protocol = protocol;
    dec.hash = hash;
    snprintf(dec.label, sizeof(dec.label), "%s", label);

    SubGhzRadioPreset preset;
    memset(&preset, 0, sizeof(preset));
    preset.frequency = 433920000;
    preset.name = furi_string_alloc_set("AM650");

    // Advance tick past the 600-tick debounce window so intentional duplicates are always stored.
    g_tick += 1000;
    bool added = subghz_history_add_to_history(history, &dec, &preset);
    assert(added);
    furi_string_free(preset.name);
}

/* ---- Tests ---- */

static void test_empty_and_single(void) {
    g_free_heap = 1024 * 1024;
    SubGhzHistory* history = subghz_history_alloc();

    subghz_history_remove_duplicates(history);
    assert(subghz_history_get_item(history) == 0);

    add_mock_item(history, &mock_proto_a, 0x11111111, "A0");
    subghz_history_remove_duplicates(history);
    assert(subghz_history_get_item(history) == 1);
    assert(subghz_history_get_hash_data(history, 0) == 0x11111111);
    assert(subghz_history_get_protocol(history, 0) == &mock_proto_a);

    subghz_history_free(history);
    assert(g_live_flipper_formats == 0);
    assert(g_rpc_open_count == 0);
}

static void test_all_unique(void) {
    g_free_heap = 1024 * 1024;
    SubGhzHistory* history = subghz_history_alloc();
    FuriString* str = furi_string_alloc();

    for(uint32_t i = 0; i < 20; i++) {
        char buf[16];
        snprintf(buf, sizeof(buf), "U%u", i);
        add_mock_item(history, &mock_proto_a, 0x1000 + i, buf);
    }

    subghz_history_remove_duplicates(history);
    assert(subghz_history_get_item(history) == 20);

    for(uint16_t i = 0; i < 20; i++) {
        char buf[16];
        snprintf(buf, sizeof(buf), "U%u", i);
        assert(subghz_history_get_hash_data(history, i) == 0x1000U + i);
        subghz_history_get_text_item_menu(history, str, i);
        assert(strcmp(furi_string_get_cstr(str), buf) == 0);
    }

    furi_string_free(str);
    subghz_history_free(history);
    assert(g_live_flipper_formats == 0);
}

static void run_duplicates_latest_and_order(size_t free_heap_for_dedup) {
    g_free_heap = 1024 * 1024;
    g_rtc_sec = 10;
    SubGhzHistory* history = subghz_history_alloc();
    FuriString* str = furi_string_alloc();

    // Sequence: A0(t=10), B0(t=11), A1(t=12), C0(t=13), B1(t=14), A2(t=15)
    // Expected survivors in order: C0(t=13, rep=0), B1(t=14, rep=1), A2(t=15, rep=2)
    add_mock_item(history, &mock_proto_a, 0xAAAA, "A0");
    add_mock_item(history, &mock_proto_a, 0xBBBB, "B0");
    add_mock_item(history, &mock_proto_a, 0xAAAA, "A1");
    add_mock_item(history, &mock_proto_a, 0xCCCC, "C0");
    add_mock_item(history, &mock_proto_a, 0xBBBB, "B1");
    add_mock_item(history, &mock_proto_a, 0xAAAA, "A2");

    g_free_heap = free_heap_for_dedup;
    subghz_history_remove_duplicates(history);
    g_free_heap = 1024 * 1024;

    assert(subghz_history_get_item(history) == 3);

    assert(subghz_history_get_hash_data(history, 0) == 0xCCCC);
    assert(subghz_history_get_repeats(history, 0) == 0);
    assert(subghz_history_get_datetime(history, 0).second == 13);
    subghz_history_get_text_item_menu(history, str, 0);
    assert(strcmp(furi_string_get_cstr(str), "C0") == 0);

    assert(subghz_history_get_hash_data(history, 1) == 0xBBBB);
    assert(subghz_history_get_repeats(history, 1) == 1);
    assert(subghz_history_get_datetime(history, 1).second == 14);
    subghz_history_get_text_item_menu(history, str, 1);
    assert(strcmp(furi_string_get_cstr(str), "B1") == 0);

    assert(subghz_history_get_hash_data(history, 2) == 0xAAAA);
    assert(subghz_history_get_repeats(history, 2) == 2);
    assert(subghz_history_get_datetime(history, 2).second == 15);
    subghz_history_get_text_item_menu(history, str, 2);
    assert(strcmp(furi_string_get_cstr(str), "A2") == 0);

    furi_string_free(str);
    subghz_history_free(history);
    assert(g_live_flipper_formats == 0);
}

static void test_same_hash_different_protocol(void) {
    g_free_heap = 1024 * 1024;
    SubGhzHistory* history = subghz_history_alloc();
    FuriString* str = furi_string_alloc();

    // Same hash_data (including 0) with different protocol pointers must be kept separately.
    add_mock_item(history, &mock_proto_a, 0x00000000, "A_zero_0");
    add_mock_item(history, &mock_proto_b, 0x00000000, "B_zero_0");
    add_mock_item(history, &mock_proto_a, 0xDEADBEEF, "A_dead_0");
    add_mock_item(history, &mock_proto_b, 0xDEADBEEF, "B_dead_0");
    add_mock_item(history, &mock_proto_a, 0x00000000, "A_zero_1");
    add_mock_item(history, &mock_proto_b, 0xDEADBEEF, "B_dead_1");

    subghz_history_remove_duplicates(history);
    assert(subghz_history_get_item(history) == 4);

    assert(subghz_history_get_protocol(history, 0) == &mock_proto_b);
    assert(subghz_history_get_hash_data(history, 0) == 0x00000000);
    subghz_history_get_text_item_menu(history, str, 0);
    assert(strcmp(furi_string_get_cstr(str), "B_zero_0") == 0);

    assert(subghz_history_get_protocol(history, 1) == &mock_proto_a);
    assert(subghz_history_get_hash_data(history, 1) == 0xDEADBEEF);
    subghz_history_get_text_item_menu(history, str, 1);
    assert(strcmp(furi_string_get_cstr(str), "A_dead_0") == 0);

    assert(subghz_history_get_protocol(history, 2) == &mock_proto_a);
    assert(subghz_history_get_hash_data(history, 2) == 0x00000000);
    assert(subghz_history_get_repeats(history, 2) == 1);
    subghz_history_get_text_item_menu(history, str, 2);
    assert(strcmp(furi_string_get_cstr(str), "A_zero_1") == 0);

    assert(subghz_history_get_protocol(history, 3) == &mock_proto_b);
    assert(subghz_history_get_hash_data(history, 3) == 0xDEADBEEF);
    assert(subghz_history_get_repeats(history, 3) == 1);
    subghz_history_get_text_item_menu(history, str, 3);
    assert(strcmp(furi_string_get_cstr(str), "B_dead_1") == 0);

    furi_string_free(str);
    subghz_history_free(history);
    assert(g_live_flipper_formats == 0);
}

static void test_reset_and_delete_item(void) {
    g_free_heap = 1024 * 1024;
    SubGhzHistory* history = subghz_history_alloc();
    FuriString* str = furi_string_alloc();

    add_mock_item(history, &mock_proto_a, 0x10, "X0");
    add_mock_item(history, &mock_proto_a, 0x20, "X1");
    add_mock_item(history, &mock_proto_a, 0x30, "X2");
    assert(subghz_history_get_item(history) == 3);

    subghz_history_delete_item(history, 1);
    assert(subghz_history_get_item(history) == 2);
    subghz_history_get_text_item_menu(history, str, 0);
    assert(strcmp(furi_string_get_cstr(str), "X0") == 0);
    subghz_history_get_text_item_menu(history, str, 1);
    assert(strcmp(furi_string_get_cstr(str), "X2") == 0);

    subghz_history_reset(history);
    assert(subghz_history_get_item(history) == 0);
    assert(g_live_flipper_formats == 0);

    furi_string_free(str);
    subghz_history_free(history);
    assert(g_live_flipper_formats == 0);
}

static uint64_t monotonic_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static void test_benchmark(bool print_timing, bool low_heap_fallback) {
    const uint32_t unique_keys = 50;
    const uint32_t rounds = 40; // 2000 total items, 1950 duplicates
    g_free_heap = 16 * 1024 * 1024;
    SubGhzHistory* history = subghz_history_alloc();

    for(uint32_t r = 0; r < rounds; r++) {
        for(uint32_t k = 0; k < unique_keys; k++) {
            char label[24];
            snprintf(label, sizeof(label), "K%u_R%u", k, r);
            const SubGhzProtocol* proto = (k & 1) ? &mock_proto_b : &mock_proto_a;
            add_mock_item(history, proto, 0x50000 + (k / 2), label);
        }
    }
    assert(subghz_history_get_item(history) == unique_keys * rounds);

    if(low_heap_fallback) {
        g_free_heap = 4 * 1024;
    }
    uint64_t t0 = monotonic_ns();
    subghz_history_remove_duplicates(history);
    uint64_t t1 = monotonic_ns();
    g_free_heap = 16 * 1024 * 1024;

    assert(subghz_history_get_item(history) == unique_keys);
    for(uint16_t k = 0; k < unique_keys; k++) {
        assert(subghz_history_get_repeats(history, k) == rounds - 1);
        const SubGhzProtocol* expected_proto = (k & 1) ? &mock_proto_b : &mock_proto_a;
        assert(subghz_history_get_protocol(history, k) == expected_proto);
        assert(subghz_history_get_hash_data(history, k) == 0x50000U + (k / 2));
    }

    if(print_timing) {
        double ms = (double)(t1 - t0) / 1e6;
        printf(
            "benchmark [%s] (%u items -> %u unique): %.3f ms\n",
            low_heap_fallback ? "low-heap O(N^2) fallback" : "hash-set O(N)",
            unique_keys * rounds,
            unique_keys,
            ms);
    }

    subghz_history_free(history);
    assert(g_live_flipper_formats == 0);
}

int main(int argc, char** argv) {
    bool bench = (argc > 1 && strcmp(argv[1], "--bench") == 0);

    test_empty_and_single();
    test_all_unique();
    test_reset_and_delete_item();
    // Hash set path
    run_duplicates_latest_and_order(1024 * 1024);
    // Low-heap O(N^2) fallback path (free_heap <= SUBGHZ_HISTORY_FREE_HEAP)
    run_duplicates_latest_and_order(4 * 1024);
    // Just barely above SUBGHZ_HISTORY_FREE_HEAP but too small for table_bytes
    run_duplicates_latest_and_order(8 * 1024 + 8);
    // Plenty of heap in total, but no single block large enough for the table
    g_max_free_block = 64;
    run_duplicates_latest_and_order(1024 * 1024);
    g_max_free_block = SIZE_MAX;
    test_same_hash_different_protocol();
    test_benchmark(bench, false);
    test_benchmark(bench, true);

    printf("subghz_history host tests passed\n");
    return 0;
}
