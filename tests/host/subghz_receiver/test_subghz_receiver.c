#define _POSIX_C_SOURCE 200809L

#include <lib/subghz/receiver.h>
#include <lib/subghz/registry.h>

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* ---- Optional allocator wrapping for zero-alloc and no-malloc(0) checks ---- */
#ifdef WRAP_ALLOCATORS
void* __real_malloc(size_t size);
void* __real_calloc(size_t nmemb, size_t size);
void __real_free(void* ptr);

static size_t g_alloc_calls = 0;
static size_t g_zero_alloc_calls = 0;

void* __wrap_malloc(size_t size) {
    g_alloc_calls++;
    if(size == 0) {
        g_zero_alloc_calls++;
    }
    return __real_malloc(size);
}

void* __wrap_calloc(size_t nmemb, size_t size) {
    g_alloc_calls++;
    if(nmemb == 0 || size == 0) {
        g_zero_alloc_calls++;
    }
    return __real_calloc(nmemb, size);
}

void __wrap_free(void* ptr) {
    __real_free(ptr);
}

static void alloc_counter_reset(void) {
    g_alloc_calls = 0;
    g_zero_alloc_calls = 0;
}
#else
static void alloc_counter_reset(void) {
}
#endif

/* ---- Minimal SubGhzEnvironment & base.c stubs needed by receiver.c ---- */
struct SubGhzEnvironment {
    const SubGhzProtocolRegistry* registry;
};

const SubGhzProtocolRegistry*
    subghz_environment_get_protocol_registry(SubGhzEnvironment* instance) {
    assert(instance != NULL);
    return instance->registry;
}

void subghz_protocol_decoder_base_set_decoder_callback(
    SubGhzProtocolDecoderBase* decoder_base,
    SubGhzProtocolDecoderBaseRxCallback callback,
    void* context) {
    assert(decoder_base != NULL);
    decoder_base->callback = callback;
    decoder_base->context = context;
}

/* ---- Mock decoder infrastructure ---- */
#define MAX_LOG_ENTRIES 256

typedef struct {
    SubGhzProtocolDecoderBase base;
    size_t id;
    size_t feed_count;
    size_t reset_count;
    bool last_level;
    uint32_t last_duration;
    bool trigger_rx_callback;
    uint32_t state;
} MockDecoder;

typedef struct {
    size_t id;
    bool level;
    uint32_t duration;
} FeedLogEntry;

static FeedLogEntry g_feed_log[MAX_LOG_ENTRIES];
static size_t g_feed_log_count = 0;
static bool g_record_feed_log = true;

static void feed_log_reset(void) {
    g_feed_log_count = 0;
}

static size_t g_next_alloc_id = 0;
static const SubGhzProtocol* const* g_alloc_protocols = NULL;
static size_t g_alloc_protocols_count = 0;

static void* mock_decoder_alloc(SubGhzEnvironment* environment) {
    (void)environment;
    assert(g_next_alloc_id < g_alloc_protocols_count);
    MockDecoder* dec = calloc(1, sizeof(MockDecoder));
    assert(dec != NULL);
    dec->base.protocol = g_alloc_protocols[g_next_alloc_id];
    dec->id = g_next_alloc_id;
    g_next_alloc_id++;
    return dec;
}

static void mock_decoder_free(void* context) {
    free(context);
}

__attribute__((noinline)) static void
    mock_decoder_feed(void* context, bool level, uint32_t duration) {
    MockDecoder* dec = context;
    dec->feed_count++;
    dec->last_level = level;
    dec->last_duration = duration;
    dec->state = (dec->state * 31u) ^ duration ^ (uint32_t)level;

    if(g_record_feed_log && g_feed_log_count < MAX_LOG_ENTRIES) {
        g_feed_log[g_feed_log_count].id = dec->id;
        g_feed_log[g_feed_log_count].level = level;
        g_feed_log[g_feed_log_count].duration = duration;
        g_feed_log_count++;
    }

    if(dec->trigger_rx_callback && dec->base.callback != NULL) {
        dec->base.callback(&dec->base, dec->base.context);
    }
}

static void mock_decoder_reset(void* context) {
    MockDecoder* dec = context;
    dec->reset_count++;
}

static const SubGhzProtocolDecoder g_mock_decoder_vtable = {
    .alloc = mock_decoder_alloc,
    .free = mock_decoder_free,
    .feed = mock_decoder_feed,
    .reset = mock_decoder_reset,
};

static const SubGhzProtocolDecoder g_mock_decoder_null_feed_vtable = {
    .alloc = mock_decoder_alloc,
    .free = mock_decoder_free,
    .feed = NULL,
    .reset = mock_decoder_reset,
};

static const SubGhzProtocolDecoder g_mock_decoder_null_alloc_vtable = {
    .alloc = NULL,
    .free = mock_decoder_free,
    .feed = mock_decoder_feed,
    .reset = mock_decoder_reset,
};

/* ---- Test 1: Dispatch order, filter == 0, ignore_filter toggles, repeated updates ---- */
static void test_dispatch_order_and_filters(void) {
    static const SubGhzProtocol proto_am_0 = {
        .name = "ProtoAM0",
        .type = SubGhzProtocolTypeStatic,
        .flag = SubGhzProtocolFlag_Decodable | SubGhzProtocolFlag_AM,
        .decoder = &g_mock_decoder_vtable,
        .filter = 0,
    };
    static const SubGhzProtocol proto_weather = {
        .name = "ProtoWeather",
        .type = SubGhzProtocolTypeStatic,
        .flag = SubGhzProtocolFlag_Decodable | SubGhzProtocolFlag_AM,
        .decoder = &g_mock_decoder_vtable,
        .filter = SubGhzProtocolFilter_Weather,
    };
    static const SubGhzProtocol proto_no_decoder = {
        .name = "ProtoNoDecoder",
        .type = SubGhzProtocolTypeRAW,
        .flag = SubGhzProtocolFlag_RAW,
        .decoder = NULL,
        .filter = 0,
    };
    static const SubGhzProtocol proto_null_alloc = {
        .name = "ProtoNullAlloc",
        .type = SubGhzProtocolTypeStatic,
        .flag = SubGhzProtocolFlag_Decodable | SubGhzProtocolFlag_AM,
        .decoder = &g_mock_decoder_null_alloc_vtable,
        .filter = 0,
    };
    static const SubGhzProtocol proto_null_feed = {
        .name = "ProtoNullFeed",
        .type = SubGhzProtocolTypeStatic,
        .flag = SubGhzProtocolFlag_Decodable | SubGhzProtocolFlag_AM,
        .decoder = &g_mock_decoder_null_feed_vtable,
        .filter = 0,
    };
    static const SubGhzProtocol proto_sensors = {
        .name = "ProtoSensors",
        .type = SubGhzProtocolTypeStatic,
        .flag = SubGhzProtocolFlag_Decodable | SubGhzProtocolFlag_AM,
        .decoder = &g_mock_decoder_vtable,
        .filter = SubGhzProtocolFilter_Sensors,
    };
    static const SubGhzProtocol proto_fm_alarms = {
        .name = "ProtoFMAlarms",
        .type = SubGhzProtocolTypeDynamic,
        .flag = SubGhzProtocolFlag_Decodable | SubGhzProtocolFlag_FM,
        .decoder = &g_mock_decoder_vtable,
        .filter = SubGhzProtocolFilter_Alarms,
    };
    static const SubGhzProtocol proto_raw_decodable = {
        .name = "ProtoRAW",
        .type = SubGhzProtocolTypeRAW,
        .flag = SubGhzProtocolFlag_RAW,
        .decoder = &g_mock_decoder_vtable,
        .filter = 0,
    };

    const SubGhzProtocol* const registry_items[] = {
        &proto_am_0,
        &proto_weather,
        &proto_no_decoder,
        &proto_null_alloc,
        &proto_null_feed,
        &proto_sensors,
        &proto_fm_alarms,
        &proto_raw_decodable,
    };
    /* Only protocols with decoder && decoder->alloc are allocated by receiver: */
    const SubGhzProtocol* const alloc_items[] = {
        &proto_am_0, /* id 0 */
        &proto_weather, /* id 1 */
        &proto_null_feed, /* id 2 (feed == NULL, must be skipped) */
        &proto_sensors, /* id 3 */
        &proto_fm_alarms, /* id 4 */
        &proto_raw_decodable, /* id 5 */
    };

    SubGhzProtocolRegistry registry = {
        .items = registry_items,
        .size = sizeof(registry_items) / sizeof(registry_items[0]),
    };
    SubGhzEnvironment env = {.registry = &registry};

    g_alloc_protocols = alloc_items;
    g_alloc_protocols_count = sizeof(alloc_items) / sizeof(alloc_items[0]);
    g_next_alloc_id = 0;
    g_record_feed_log = true;

    SubGhzReceiver* receiver = subghz_receiver_alloc_init(&env);
    assert(receiver != NULL);
    assert(g_next_alloc_id == g_alloc_protocols_count);

    /* Default filter == 0: nothing should be dispatched */
    feed_log_reset();
    subghz_receiver_decode(receiver, true, 500);
    assert(g_feed_log_count == 0);

    /* Set filter = Decodable: expect ids 0, 1, 3, 4 in exact order (id 2 has NULL feed, id 5 is RAW) */
    alloc_counter_reset();
    subghz_receiver_set_filter(receiver, SubGhzProtocolFlag_Decodable);
    feed_log_reset();
    subghz_receiver_decode(receiver, true, 350);
#ifdef WRAP_ALLOCATORS
    assert(g_alloc_calls == 0);
#endif
    assert(g_feed_log_count == 4);
    assert(g_feed_log[0].id == 0 && g_feed_log[0].level == true && g_feed_log[0].duration == 350);
    assert(g_feed_log[1].id == 1 && g_feed_log[1].level == true && g_feed_log[1].duration == 350);
    assert(g_feed_log[2].id == 3 && g_feed_log[2].level == true && g_feed_log[2].duration == 350);
    assert(g_feed_log[3].id == 4 && g_feed_log[3].level == true && g_feed_log[3].duration == 350);

    /* Toggle ignore_filter: ignore Weather -> expect 0, 3, 4 */
    alloc_counter_reset();
    subghz_receiver_set_ignore_filter(receiver, SubGhzProtocolFilter_Weather);
    feed_log_reset();
    subghz_receiver_decode(receiver, false, 700);
#ifdef WRAP_ALLOCATORS
    assert(g_alloc_calls == 0);
#endif
    assert(g_feed_log_count == 3);
    assert(g_feed_log[0].id == 0 && g_feed_log[0].level == false && g_feed_log[0].duration == 700);
    assert(g_feed_log[1].id == 3 && g_feed_log[1].level == false && g_feed_log[1].duration == 700);
    assert(g_feed_log[2].id == 4 && g_feed_log[2].level == false && g_feed_log[2].duration == 700);

    /* Ignore Weather | Sensors | Alarms -> expect only 0 */
    alloc_counter_reset();
    subghz_receiver_set_ignore_filter(
        receiver,
        SubGhzProtocolFilter_Weather | SubGhzProtocolFilter_Sensors | SubGhzProtocolFilter_Alarms);
    feed_log_reset();
    subghz_receiver_decode(receiver, true, 120);
#ifdef WRAP_ALLOCATORS
    assert(g_alloc_calls == 0);
#endif
    assert(g_feed_log_count == 1);
    assert(g_feed_log[0].id == 0 && g_feed_log[0].duration == 120);

    /* Repeated filter change: switch to RAW only -> expect only 5 */
    alloc_counter_reset();
    subghz_receiver_set_filter(receiver, SubGhzProtocolFlag_RAW);
    feed_log_reset();
    subghz_receiver_decode(receiver, false, 999);
#ifdef WRAP_ALLOCATORS
    assert(g_alloc_calls == 0);
#endif
    assert(g_feed_log_count == 1);
    assert(g_feed_log[0].id == 5 && g_feed_log[0].duration == 999);

    /* Clear ignore_filter and set Decodable | RAW -> expect 0, 1, 3, 4, 5 in exact order */
    alloc_counter_reset();
    subghz_receiver_set_ignore_filter(receiver, 0);
    subghz_receiver_set_filter(receiver, SubGhzProtocolFlag_Decodable | SubGhzProtocolFlag_RAW);
    feed_log_reset();
    subghz_receiver_decode(receiver, true, 42);
#ifdef WRAP_ALLOCATORS
    assert(g_alloc_calls == 0);
#endif
    assert(g_feed_log_count == 5);
    assert(g_feed_log[0].id == 0);
    assert(g_feed_log[1].id == 1);
    assert(g_feed_log[2].id == 3);
    assert(g_feed_log[3].id == 4);
    assert(g_feed_log[4].id == 5);

    /* Set filter back to 0 -> expect 0 dispatches */
    alloc_counter_reset();
    subghz_receiver_set_filter(receiver, 0);
    feed_log_reset();
    subghz_receiver_decode(receiver, false, 10);
#ifdef WRAP_ALLOCATORS
    assert(g_alloc_calls == 0);
#endif
    assert(g_feed_log_count == 0);

    subghz_receiver_free(receiver);
}

/* ---- Test 2: Empty registry & no decodable slots (no malloc(0)) ---- */
static void test_empty_registry(void) {
    SubGhzProtocolRegistry empty_registry = {
        .items = NULL,
        .size = 0,
    };
    SubGhzEnvironment env = {.registry = &empty_registry};

    alloc_counter_reset();
    SubGhzReceiver* receiver = subghz_receiver_alloc_init(&env);
    assert(receiver != NULL);
#ifdef WRAP_ALLOCATORS
    assert(g_zero_alloc_calls == 0);
#endif

    subghz_receiver_set_filter(receiver, SubGhzProtocolFlag_Decodable);
    subghz_receiver_set_ignore_filter(receiver, SubGhzProtocolFilter_Weather);
    subghz_receiver_decode(receiver, true, 100);
    subghz_receiver_reset(receiver);
    assert(subghz_receiver_search_decoder_base_by_name(receiver, "Missing") == NULL);
    subghz_receiver_free(receiver);

    /* Registry with only non-decodable protocol (decoder == NULL) */
    static const SubGhzProtocol proto_raw_only = {
        .name = "OnlyRAW",
        .type = SubGhzProtocolTypeRAW,
        .flag = SubGhzProtocolFlag_RAW,
        .decoder = NULL,
        .filter = 0,
    };
    const SubGhzProtocol* const items[] = {&proto_raw_only};
    SubGhzProtocolRegistry raw_registry = {.items = items, .size = 1};
    env.registry = &raw_registry;

    alloc_counter_reset();
    receiver = subghz_receiver_alloc_init(&env);
    assert(receiver != NULL);
#ifdef WRAP_ALLOCATORS
    assert(g_zero_alloc_calls == 0);
#endif
    subghz_receiver_set_filter(receiver, SubGhzProtocolFlag_Decodable);
    subghz_receiver_decode(receiver, false, 200);
    subghz_receiver_reset(receiver);
    assert(subghz_receiver_search_decoder_base_by_name(receiver, "OnlyRAW") == NULL);
    subghz_receiver_free(receiver);
}

/* ---- Test 3: Unchanged reset, rx_callback, and search_decoder_base_by_name ---- */
typedef struct {
    size_t count;
    SubGhzReceiver* last_receiver;
    SubGhzProtocolDecoderBase* last_base;
} RxCallbackRecord;

static void test_rx_callback(
    SubGhzReceiver* receiver,
    SubGhzProtocolDecoderBase* decoder_base,
    void* context) {
    RxCallbackRecord* rec = context;
    rec->count++;
    rec->last_receiver = receiver;
    rec->last_base = decoder_base;
}

static void test_reset_callback_and_search(void) {
    static const SubGhzProtocol proto_a = {
        .name = "ActiveProto",
        .type = SubGhzProtocolTypeStatic,
        .flag = SubGhzProtocolFlag_Decodable,
        .decoder = &g_mock_decoder_vtable,
        .filter = 0,
    };
    static const SubGhzProtocol proto_b = {
        .name = "IgnoredProto",
        .type = SubGhzProtocolTypeStatic,
        .flag = SubGhzProtocolFlag_Decodable,
        .decoder = &g_mock_decoder_vtable,
        .filter = SubGhzProtocolFilter_Weather,
    };
    static const SubGhzProtocol proto_c = {
        .name = "RawProto",
        .type = SubGhzProtocolTypeRAW,
        .flag = SubGhzProtocolFlag_RAW,
        .decoder = &g_mock_decoder_vtable,
        .filter = 0,
    };

    const SubGhzProtocol* const items[] = {&proto_a, &proto_b, &proto_c};
    SubGhzProtocolRegistry registry = {
        .items = items,
        .size = sizeof(items) / sizeof(items[0]),
    };
    SubGhzEnvironment env = {.registry = &registry};

    g_alloc_protocols = items;
    g_alloc_protocols_count = sizeof(items) / sizeof(items[0]);
    g_next_alloc_id = 0;
    g_record_feed_log = true;

    SubGhzReceiver* receiver = subghz_receiver_alloc_init(&env);
    subghz_receiver_set_filter(receiver, SubGhzProtocolFlag_Decodable);
    subghz_receiver_set_ignore_filter(receiver, SubGhzProtocolFilter_Weather);

    /* Name lookup must still find active, ignored, and flag-filtered decoders */
    SubGhzProtocolDecoderBase* base_a =
        subghz_receiver_search_decoder_base_by_name(receiver, "ActiveProto");
    SubGhzProtocolDecoderBase* base_b =
        subghz_receiver_search_decoder_base_by_name(receiver, "IgnoredProto");
    SubGhzProtocolDecoderBase* base_c =
        subghz_receiver_search_decoder_base_by_name(receiver, "RawProto");
    assert(base_a != NULL && strcmp(base_a->protocol->name, "ActiveProto") == 0);
    assert(base_b != NULL && strcmp(base_b->protocol->name, "IgnoredProto") == 0);
    assert(base_c != NULL && strcmp(base_c->protocol->name, "RawProto") == 0);
    assert(subghz_receiver_search_decoder_base_by_name(receiver, "NonExistent") == NULL);

    MockDecoder* dec_a = (MockDecoder*)base_a;
    MockDecoder* dec_b = (MockDecoder*)base_b;
    MockDecoder* dec_c = (MockDecoder*)base_c;

    /* Reset must reset ALL allocated slots regardless of filters */
    subghz_receiver_reset(receiver);
    assert(dec_a->reset_count == 1);
    assert(dec_b->reset_count == 1);
    assert(dec_c->reset_count == 1);

    /* Callback delivery works for active decoders and not for filtered-out decoders */
    RxCallbackRecord cb_rec = {0};
    subghz_receiver_set_rx_callback(receiver, test_rx_callback, &cb_rec);
    dec_a->trigger_rx_callback = true;
    dec_b->trigger_rx_callback = true;
    dec_c->trigger_rx_callback = true;

    subghz_receiver_decode(receiver, true, 500);
    assert(cb_rec.count == 1);
    assert(cb_rec.last_receiver == receiver);
    assert(cb_rec.last_base == base_a);

    /* Re-enabling IgnoredProto delivers callbacks for both ActiveProto and IgnoredProto */
    subghz_receiver_set_ignore_filter(receiver, 0);
    subghz_receiver_decode(receiver, false, 600);
    assert(cb_rec.count == 3);
    assert(cb_rec.last_base == base_b);

    subghz_receiver_free(receiver);
}

/* ---- Benchmark: 86 AM slots with 40 ignored/filtered-out protocols ---- */
#define BENCH_TOTAL_SLOTS   86
#define BENCH_IGNORED_SLOTS 40
#define BENCH_ACTIVE_SLOTS  (BENCH_TOTAL_SLOTS - BENCH_IGNORED_SLOTS)
#define BENCH_PULSES        100000

typedef struct {
    SubGhzProtocolEncoderBase* base;
} BaselineSlot;

__attribute__((noinline)) static void baseline_decode_full_scan(
    const BaselineSlot* slots,
    size_t slot_count,
    SubGhzProtocolFlag filter,
    SubGhzProtocolFilter ignore_filter,
    bool level,
    uint32_t duration) {
    for(size_t i = 0; i < slot_count; ++i) {
        if((slots[i].base->protocol->flag & filter) != 0 &&
           (slots[i].base->protocol->filter & ignore_filter) == 0) {
            slots[i].base->protocol->decoder->feed(slots[i].base, level, duration);
        }
    }
}

static double now_sec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static void run_benchmark(bool print_results) {
    static SubGhzProtocol bench_protos[BENCH_TOTAL_SLOTS];
    static char bench_names[BENCH_TOTAL_SLOTS][24];
    static const SubGhzProtocol* bench_items[BENCH_TOTAL_SLOTS];

    const SubGhzProtocolFilter ignore_mask =
        SubGhzProtocolFilter_Weather | SubGhzProtocolFilter_Sensors | SubGhzProtocolFilter_Alarms |
        SubGhzProtocolFilter_TPMS | SubGhzProtocolFilter_Princeton |
        SubGhzProtocolFilter_NiceFlorS | SubGhzProtocolFilter_ReversRB2;

    for(size_t i = 0; i < BENCH_TOTAL_SLOTS; ++i) {
        snprintf(bench_names[i], sizeof(bench_names[i]), "BenchProto_%02zu", i);
        bench_protos[i].name = bench_names[i];
        bench_protos[i].type = SubGhzProtocolTypeStatic;
        bench_protos[i].flag = SubGhzProtocolFlag_Decodable | SubGhzProtocolFlag_AM;
        bench_protos[i].decoder = &g_mock_decoder_vtable;
        if(i < 25) {
            bench_protos[i].filter = SubGhzProtocolFilter_Weather;
        } else if(i < 33) {
            bench_protos[i].filter = SubGhzProtocolFilter_Sensors;
        } else if(i < 35) {
            bench_protos[i].filter = SubGhzProtocolFilter_Alarms;
        } else if(i == 35) {
            bench_protos[i].filter = SubGhzProtocolFilter_TPMS;
        } else if(i == 36) {
            bench_protos[i].filter = SubGhzProtocolFilter_Princeton;
        } else if(i == 37) {
            bench_protos[i].filter = SubGhzProtocolFilter_NiceFlorS;
        } else if(i == 38) {
            bench_protos[i].filter = SubGhzProtocolFilter_ReversRB2;
        } else if(i == 39) {
            /* 40th filtered-out slot: non-decodable RAW flag */
            bench_protos[i].flag = SubGhzProtocolFlag_RAW;
            bench_protos[i].filter = 0;
        } else {
            bench_protos[i].filter = 0;
        }
        bench_items[i] = &bench_protos[i];
    }

    SubGhzProtocolRegistry registry = {
        .items = bench_items,
        .size = BENCH_TOTAL_SLOTS,
    };
    SubGhzEnvironment env = {.registry = &registry};

    g_alloc_protocols = bench_items;
    g_alloc_protocols_count = BENCH_TOTAL_SLOTS;
    g_next_alloc_id = 0;
    g_record_feed_log = false;

    SubGhzReceiver* receiver = subghz_receiver_alloc_init(&env);
    subghz_receiver_set_filter(receiver, SubGhzProtocolFlag_Decodable);
    subghz_receiver_set_ignore_filter(receiver, ignore_mask);

    /* Allocate matching baseline slots with identical layout */
    BaselineSlot baseline_slots[BENCH_TOTAL_SLOTS];
    MockDecoder* baseline_decoders[BENCH_TOTAL_SLOTS];
    for(size_t i = 0; i < BENCH_TOTAL_SLOTS; ++i) {
        baseline_decoders[i] = calloc(1, sizeof(MockDecoder));
        assert(baseline_decoders[i] != NULL);
        baseline_decoders[i]->base.protocol = bench_items[i];
        baseline_decoders[i]->id = i;
        baseline_slots[i].base = (SubGhzProtocolEncoderBase*)baseline_decoders[i];
    }

    const size_t pulses = print_results ? BENCH_PULSES : 1000;

    double t0 = now_sec();
    for(size_t p = 0; p < pulses; ++p) {
        baseline_decode_full_scan(
            baseline_slots,
            BENCH_TOTAL_SLOTS,
            SubGhzProtocolFlag_Decodable,
            ignore_mask,
            (p & 1u) != 0,
            300u + (uint32_t)(p & 0xFFu));
    }
    double baseline_s = now_sec() - t0;

    double t1 = now_sec();
    for(size_t p = 0; p < pulses; ++p) {
        subghz_receiver_decode(receiver, (p & 1u) != 0, 300u + (uint32_t)(p & 0xFFu));
    }
    double cached_s = now_sec() - t1;

    /* Verify exact parity between baseline and cached dispatch */
    size_t total_baseline_feeds = 0;
    size_t total_cached_feeds = 0;
    for(size_t i = 0; i < BENCH_TOTAL_SLOTS; ++i) {
        MockDecoder* cached_dec =
            (MockDecoder*)subghz_receiver_search_decoder_base_by_name(receiver, bench_names[i]);
        assert(cached_dec != NULL);
        assert(cached_dec->feed_count == baseline_decoders[i]->feed_count);
        assert(cached_dec->state == baseline_decoders[i]->state);
        if(i < BENCH_IGNORED_SLOTS) {
            assert(cached_dec->feed_count == 0);
        } else {
            assert(cached_dec->feed_count == pulses);
        }
        total_baseline_feeds += baseline_decoders[i]->feed_count;
        total_cached_feeds += cached_dec->feed_count;
    }
    assert(total_baseline_feeds == pulses * BENCH_ACTIVE_SLOTS);
    assert(total_cached_feeds == pulses * BENCH_ACTIVE_SLOTS);

    if(print_results) {
        double speedup = cached_s > 0.0 ? (baseline_s / cached_s) : 0.0;
        printf(
            "benchmark (%zu pulses, %d slots, %d ignored / %d active):\n"
            "  baseline full-scan: %.2f ms (%.1f ns/pulse)\n"
            "  cached active_slots: %.2f ms (%.1f ns/pulse)\n"
            "  speedup: %.2fx\n",
            pulses,
            BENCH_TOTAL_SLOTS,
            BENCH_IGNORED_SLOTS,
            BENCH_ACTIVE_SLOTS,
            baseline_s * 1e3,
            (baseline_s * 1e9) / (double)pulses,
            cached_s * 1e3,
            (cached_s * 1e9) / (double)pulses,
            speedup);
    }

    for(size_t i = 0; i < BENCH_TOTAL_SLOTS; ++i) {
        free(baseline_decoders[i]);
    }
    subghz_receiver_free(receiver);
}

int main(int argc, char** argv) {
    bool bench = (argc > 1 && strcmp(argv[1], "--bench") == 0);

    test_dispatch_order_and_filters();
    test_empty_registry();
    test_reset_callback_and_search();
    run_benchmark(bench);

    printf("subghz_receiver host tests passed\n");
    return 0;
}
