// Host regression test and benchmark for applications/main/nfc/views/dict_attack.c:
// verifies that dict_attack_update_mf_classic commits all MIFARE Classic progress fields
// inside a single with_view_model(..., true) cycle, preserves model->header when state->header
// is NULL, clears is_key_attack, matches the 11-setter path field-for-field, and reduces
// commits 11x across 3,952 simulated updates.

#define _POSIX_C_SOURCE 199309L

#include <time.h>

#include "dict_attack.c"

struct FuriString {
    char buf[128];
};

FuriString* furi_string_alloc(void) {
    return calloc(1, sizeof(FuriString));
}

void furi_string_free(FuriString* str) {
    free(str);
}

void furi_string_reset(FuriString* str) {
    str->buf[0] = '\0';
}

void furi_string_set(FuriString* str, const char* cstr) {
    snprintf(str->buf, sizeof(str->buf), "%s", cstr);
}

void furi_string_cat(FuriString* str, const char* cstr) {
    size_t len = strlen(str->buf);
    if(len < sizeof(str->buf) - 1) {
        snprintf(str->buf + len, sizeof(str->buf) - len, "%s", cstr);
    }
}

const char* furi_string_get_cstr(const FuriString* str) {
    return str->buf;
}

struct Canvas {
    int unused;
};

struct View {
    ViewModelType model_type;
    void* model;
    void* context;
    ViewDrawCallback draw_callback;
    ViewInputCallback input_callback;
    ViewUpdateCallback update_callback;
    void* update_callback_context;
    size_t lock_count;
    size_t unlock_count;
    bool locked;
};

void canvas_set_font(Canvas* canvas, Font font) {
    UNUSED(canvas);
    UNUSED(font);
}

void canvas_draw_str_aligned(
    Canvas* canvas,
    int32_t x,
    int32_t y,
    Align horizontal,
    Align vertical,
    const char* str) {
    UNUSED(canvas);
    UNUSED(x);
    UNUSED(y);
    UNUSED(horizontal);
    UNUSED(vertical);
    UNUSED(str);
}

void elements_progress_bar_with_text(
    Canvas* canvas,
    int32_t x,
    int32_t y,
    size_t width,
    float progress,
    const char* text) {
    UNUSED(canvas);
    UNUSED(x);
    UNUSED(y);
    UNUSED(width);
    UNUSED(progress);
    UNUSED(text);
}

void elements_multiline_text_aligned(
    Canvas* canvas,
    int32_t x,
    int32_t y,
    Align horizontal,
    Align vertical,
    const char* text) {
    UNUSED(canvas);
    UNUSED(x);
    UNUSED(y);
    UNUSED(horizontal);
    UNUSED(vertical);
    UNUSED(text);
}

void elements_button_center(Canvas* canvas, const char* str) {
    UNUSED(canvas);
    UNUSED(str);
}

View* view_alloc(void) {
    return calloc(1, sizeof(View));
}

void view_free(View* view) {
    free(view->model);
    free(view);
}

void view_set_context(View* view, void* context) {
    view->context = context;
}

void view_set_draw_callback(View* view, ViewDrawCallback callback) {
    view->draw_callback = callback;
}

void view_set_input_callback(View* view, ViewInputCallback callback) {
    view->input_callback = callback;
}

void view_set_update_callback(View* view, ViewUpdateCallback callback) {
    view->update_callback = callback;
}

void view_set_update_callback_context(View* view, void* context) {
    view->update_callback_context = context;
}

void view_allocate_model(View* view, ViewModelType type, size_t size) {
    view->model_type = type;
    view->model = calloc(1, size);
}

void* view_get_model(View* view) {
    assert(view);
    if(view->model_type == ViewModelTypeLocking) {
        assert(!view->locked);
        view->locked = true;
        view->lock_count++;
    }
    return view->model;
}

void view_unlock_model(View* view) {
    assert(view);
    if(view->model_type == ViewModelTypeLocking) {
        assert(view->locked);
        view->locked = false;
        view->unlock_count++;
    }
}

void view_commit_model(View* view, bool update) {
    assert(view);
    view_unlock_model(view);
    if(update && view->update_callback) {
        view->update_callback(view, view->update_callback_context);
    }
}

typedef struct {
    size_t update_callbacks;
} UpdateSpy;

static void spy_update_callback(View* view, void* context) {
    UNUSED(view);
    UpdateSpy* spy = context;
    spy->update_callbacks++;
}

static void assert_models_equal(const DictAttackViewModel* a, const DictAttackViewModel* b) {
    assert(strcmp(furi_string_get_cstr(a->header), furi_string_get_cstr(b->header)) == 0);
    assert(a->card_detected == b->card_detected);
    assert(a->attack_type == b->attack_type);
    assert(a->sectors_total == b->sectors_total);
    assert(a->sectors_read == b->sectors_read);
    assert(a->current_sector == b->current_sector);
    assert(a->keys_found == b->keys_found);
    assert(a->is_key_attack == b->is_key_attack);
    assert(a->key_attack_current_sector == b->key_attack_current_sector);
    assert(a->nested_phase == b->nested_phase);
    assert(a->prng_type == b->prng_type);
    assert(a->backdoor == b->backdoor);
    assert(a->nested_target_key == b->nested_target_key);
    assert(a->msb_count == b->msb_count);
    assert(a->pages_total == b->pages_total);
    assert(a->pages_read == b->pages_read);
    assert(a->key_found == b->key_found);
    assert(a->dict_keys_total == b->dict_keys_total);
    assert(a->dict_keys_current == b->dict_keys_current);
}

static void
    apply_legacy_eleven_setters(DictAttack* instance, const DictAttackMfClassicState* state) {
    dict_attack_reset_key_attack(instance);
    dict_attack_set_sectors_total(instance, state->sectors_total);
    dict_attack_set_sectors_read(instance, state->sectors_read);
    dict_attack_set_keys_found(instance, state->keys_found);
    dict_attack_set_current_dict_key(instance, state->dict_keys_current);
    dict_attack_set_current_sector(instance, state->current_sector);
    dict_attack_set_nested_phase(instance, state->nested_phase);
    dict_attack_set_prng_type(instance, state->prng_type);
    dict_attack_set_backdoor(instance, state->backdoor);
    dict_attack_set_nested_target_key(instance, state->nested_target_key);
    dict_attack_set_msb_count(instance, state->msb_count);
}

static void test_batched_update_single_commit_and_header_handling(void) {
    DictAttack* da = dict_attack_alloc();
    View* view = dict_attack_get_view(da);
    assert(view->model_type == ViewModelTypeLocking);

    UpdateSpy spy = {0};
    view_set_update_callback(view, spy_update_callback);
    view_set_update_callback_context(view, &spy);

    dict_attack_set_header(da, "MF Classic System Dictionary");
    dict_attack_set_key_attack(da, 7);

    // Reset spy and lock counters before testing batched update with header = NULL.
    spy.update_callbacks = 0;
    view->lock_count = 0;
    view->unlock_count = 0;

    const DictAttackMfClassicState state = {
        .header = NULL,
        .sectors_total = 16,
        .sectors_read = 5,
        .keys_found = 11,
        .current_sector = 6,
        .dict_keys_total = 2475,
        .dict_keys_current = 1230,
        .nested_phase = MfClassicNestedPhaseCollectNtEnc,
        .prng_type = MfClassicPrngTypeHard,
        .backdoor = MfClassicBackdoorAuth2,
        .nested_target_key = 13,
        .msb_count = 64,
    };

    dict_attack_update_mf_classic(da, &state);

    assert(spy.update_callbacks == 1);
    assert(view->lock_count == 1);
    assert(view->unlock_count == 1);

    DictAttackViewModel* model = view_get_model(view);
    assert(strcmp(furi_string_get_cstr(model->header), "MF Classic System Dictionary") == 0);
    assert(model->is_key_attack == false);
    assert(model->sectors_total == 16);
    assert(model->sectors_read == 5);
    assert(model->keys_found == 11);
    assert(model->current_sector == 6);
    assert(model->dict_keys_total == 2475);
    assert(model->dict_keys_current == 1230);
    assert(model->nested_phase == MfClassicNestedPhaseCollectNtEnc);
    assert(model->prng_type == MfClassicPrngTypeHard);
    assert(model->backdoor == MfClassicBackdoorAuth2);
    assert(model->nested_target_key == 13);
    assert(model->msb_count == 64);
    view_unlock_model(view);

    // Now update with a non-NULL header and verify header changes in 1 commit.
    spy.update_callbacks = 0;
    view->lock_count = 0;
    view->unlock_count = 0;

    DictAttackMfClassicState with_header = state;
    with_header.header = "MF Classic User Dictionary";
    with_header.dict_keys_total = 500;
    with_header.dict_keys_current = 0;

    dict_attack_update_mf_classic(da, &with_header);

    assert(spy.update_callbacks == 1);
    assert(view->lock_count == 1);
    assert(view->unlock_count == 1);

    model = view_get_model(view);
    assert(strcmp(furi_string_get_cstr(model->header), "MF Classic User Dictionary") == 0);
    assert(model->dict_keys_total == 500);
    assert(model->dict_keys_current == 0);
    view_unlock_model(view);

    dict_attack_free(da);
}

static void test_batched_update_matches_eleven_setters(void) {
    DictAttack* batched = dict_attack_alloc();
    DictAttack* legacy = dict_attack_alloc();

    UpdateSpy batched_spy = {0};
    UpdateSpy legacy_spy = {0};
    view_set_update_callback(dict_attack_get_view(batched), spy_update_callback);
    view_set_update_callback_context(dict_attack_get_view(batched), &batched_spy);
    view_set_update_callback(dict_attack_get_view(legacy), spy_update_callback);
    view_set_update_callback_context(dict_attack_get_view(legacy), &legacy_spy);

    dict_attack_set_header(batched, "MF Classic System Dictionary");
    dict_attack_set_header(legacy, "MF Classic System Dictionary");
    dict_attack_set_total_dict_keys(batched, 2475);
    dict_attack_set_total_dict_keys(legacy, 2475);
    dict_attack_set_card_state(batched, true);
    dict_attack_set_card_state(legacy, true);
    dict_attack_set_key_attack(batched, 3);
    dict_attack_set_key_attack(legacy, 3);

    batched_spy.update_callbacks = 0;
    legacy_spy.update_callbacks = 0;

    const DictAttackMfClassicState state = {
        .header = NULL,
        .sectors_total = 16,
        .sectors_read = 9,
        .keys_found = 19,
        .current_sector = 10,
        .dict_keys_total = 2475,
        .dict_keys_current = 890,
        .nested_phase = MfClassicNestedPhaseDictAttack,
        .prng_type = MfClassicPrngTypeWeak,
        .backdoor = MfClassicBackdoorNone,
        .nested_target_key = 21,
        .msb_count = 128,
    };

    dict_attack_update_mf_classic(batched, &state);
    apply_legacy_eleven_setters(legacy, &state);

    assert(batched_spy.update_callbacks == 1);
    assert(legacy_spy.update_callbacks == 11);

    DictAttackViewModel* batched_model = view_get_model(dict_attack_get_view(batched));
    DictAttackViewModel* legacy_model = view_get_model(dict_attack_get_view(legacy));
    assert_models_equal(batched_model, legacy_model);
    view_unlock_model(dict_attack_get_view(batched));
    view_unlock_model(dict_attack_get_view(legacy));

    dict_attack_free(batched);
    dict_attack_free(legacy);
}

static void test_ultralight_and_key_attack_setters_preserved(void) {
    DictAttack* da = dict_attack_alloc();
    View* view = dict_attack_get_view(da);

    dict_attack_set_type(da, DictAttackTypeMfUltralightC);
    dict_attack_set_pages_total(da, 48);
    dict_attack_set_pages_read(da, 44);
    dict_attack_set_key_found(da, true);
    dict_attack_set_key_attack(da, 4);

    DictAttackViewModel* model = view_get_model(view);
    assert(model->attack_type == DictAttackTypeMfUltralightC);
    assert(model->pages_total == 48);
    assert(model->pages_read == 44);
    assert(model->key_found == true);
    assert(model->is_key_attack == true);
    assert(model->key_attack_current_sector == 4);
    view_unlock_model(view);

    dict_attack_free(da);
}

static uint64_t monotonic_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static void test_benchmark_3952_updates(void) {
    enum {
        SIMULATED_UPDATES = 3952,
    };

    DictAttack* legacy = dict_attack_alloc();
    DictAttack* batched = dict_attack_alloc();

    UpdateSpy legacy_spy = {0};
    UpdateSpy batched_spy = {0};
    view_set_update_callback(dict_attack_get_view(legacy), spy_update_callback);
    view_set_update_callback_context(dict_attack_get_view(legacy), &legacy_spy);
    view_set_update_callback(dict_attack_get_view(batched), spy_update_callback);
    view_set_update_callback_context(dict_attack_get_view(batched), &batched_spy);

    dict_attack_set_header(legacy, "MF Classic System Dictionary");
    dict_attack_set_header(batched, "MF Classic System Dictionary");
    dict_attack_set_total_dict_keys(legacy, 2475);
    dict_attack_set_total_dict_keys(batched, 2475);

    legacy_spy.update_callbacks = 0;
    batched_spy.update_callbacks = 0;

    uint64_t t0 = monotonic_ns();
    for(size_t i = 0; i < SIMULATED_UPDATES; i++) {
        const DictAttackMfClassicState state = {
            .header = NULL,
            .sectors_total = 16,
            .sectors_read = (uint8_t)(i / 247),
            .keys_found = (uint8_t)((i / 247) * 2),
            .current_sector = (uint8_t)(i / 247),
            .dict_keys_total = 2475,
            .dict_keys_current = ((i % 247) + 1) * 10,
            .nested_phase = MfClassicNestedPhaseNone,
            .prng_type = MfClassicPrngTypeUnknown,
            .backdoor = MfClassicBackdoorUnknown,
            .nested_target_key = 0,
            .msb_count = 0,
        };
        apply_legacy_eleven_setters(legacy, &state);
    }
    uint64_t t1 = monotonic_ns();

    uint64_t t2 = monotonic_ns();
    for(size_t i = 0; i < SIMULATED_UPDATES; i++) {
        const DictAttackMfClassicState state = {
            .header = NULL,
            .sectors_total = 16,
            .sectors_read = (uint8_t)(i / 247),
            .keys_found = (uint8_t)((i / 247) * 2),
            .current_sector = (uint8_t)(i / 247),
            .dict_keys_total = 2475,
            .dict_keys_current = ((i % 247) + 1) * 10,
            .nested_phase = MfClassicNestedPhaseNone,
            .prng_type = MfClassicPrngTypeUnknown,
            .backdoor = MfClassicBackdoorUnknown,
            .nested_target_key = 0,
            .msb_count = 0,
        };
        dict_attack_update_mf_classic(batched, &state);
    }
    uint64_t t3 = monotonic_ns();

    assert(legacy_spy.update_callbacks == SIMULATED_UPDATES * 11);
    assert(batched_spy.update_callbacks == SIMULATED_UPDATES);
    assert(legacy_spy.update_callbacks / batched_spy.update_callbacks == 11);

    printf(
        "dict_attack_batch benchmark (%d updates): legacy=%zu commits (%.1f us), batched=%zu commits (%.1f us), reduction=%zux\n",
        SIMULATED_UPDATES,
        legacy_spy.update_callbacks,
        (double)(t1 - t0) / 1000.0,
        batched_spy.update_callbacks,
        (double)(t3 - t2) / 1000.0,
        legacy_spy.update_callbacks / batched_spy.update_callbacks);

    dict_attack_free(legacy);
    dict_attack_free(batched);
}

int main(void) {
    test_batched_update_single_commit_and_header_handling();
    test_batched_update_matches_eleven_setters();
    test_ultralight_and_key_attack_setters_preserved();
    test_benchmark_3952_updates();
    puts("dict_attack_batch: ok");
    return 0;
}
