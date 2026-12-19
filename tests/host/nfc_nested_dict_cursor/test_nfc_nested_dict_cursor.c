#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <bit_lib/bit_lib.h>
#include <nfc/helpers/crypto1.h>
#include <nfc/protocols/mf_classic/mf_classic_poller_i.h>

// Host KeysDict implementation backed by newline-separated uppercase hex lines
// (matching lib/toolbox/keys_dict.c's line-read + hex-decode work) with call counters.
struct KeysDict {
    char* lines;
    size_t lines_len;
    size_t cursor;
    size_t key_size;
    size_t total_keys;
    size_t rewind_count;
    size_t read_key_calls;
};

static uint8_t hex_nibble(char c) {
    if(c >= '0' && c <= '9') return (uint8_t)(c - '0');
    if(c >= 'A' && c <= 'F') return (uint8_t)(c - 'A' + 10);
    if(c >= 'a' && c <= 'f') return (uint8_t)(c - 'a' + 10);
    return 0;
}

static KeysDict* test_dict_alloc_from_keys(const MfClassicKey* keys, size_t count) {
    KeysDict* dict = calloc(1, sizeof(KeysDict));
    assert(dict != NULL);
    dict->key_size = sizeof(MfClassicKey);
    dict->total_keys = count;

    // 12 hex chars + '\n' = 13 bytes per key
    size_t cap = count * 13 + 1;
    dict->lines = malloc(cap);
    assert(dict->lines != NULL);

    size_t pos = 0;
    for(size_t i = 0; i < count; i++) {
        int n = snprintf(
            dict->lines + pos,
            cap - pos,
            "%02X%02X%02X%02X%02X%02X\n",
            keys[i].data[0],
            keys[i].data[1],
            keys[i].data[2],
            keys[i].data[3],
            keys[i].data[4],
            keys[i].data[5]);
        assert(n == 13);
        pos += (size_t)n;
    }
    dict->lines[pos] = '\0';
    dict->lines_len = pos;
    dict->cursor = 0;
    return dict;
}

static void test_dict_free(KeysDict* dict) {
    if(!dict) return;
    free(dict->lines);
    free(dict);
}

static void test_dict_reset_counters(KeysDict* dict) {
    if(!dict) return;
    dict->rewind_count = 0;
    dict->read_key_calls = 0;
}

bool keys_dict_rewind(KeysDict* instance) {
    assert(instance != NULL);
    instance->rewind_count++;
    instance->cursor = 0;
    return true;
}

bool keys_dict_get_next_key(KeysDict* instance, uint8_t* key, size_t key_size) {
    assert(instance != NULL);
    assert(key != NULL);
    assert(instance->key_size == key_size);

    instance->read_key_calls++;

    while(instance->cursor < instance->lines_len) {
        size_t line_start = instance->cursor;
        size_t line_end = line_start;
        while(line_end < instance->lines_len && instance->lines[line_end] != '\n') {
            line_end++;
        }
        instance->cursor = (line_end < instance->lines_len) ? (line_end + 1) : line_end;

        size_t line_len = line_end - line_start;
        if(line_len == key_size * 2) {
            for(size_t i = 0; i < key_size; i++) {
                uint8_t hi = hex_nibble(instance->lines[line_start + i * 2]);
                uint8_t lo = hex_nibble(instance->lines[line_start + i * 2 + 1]);
                key[i] = (uint8_t)((hi << 4) | lo);
            }
            return true;
        }
    }

    return false;
}

static bool
    key_matches_nonce(const MfClassicKey* key, const MfClassicNestedNonce* nonce, bool is_weak) {
    uint32_t nt_enc_plain = crypto1_decrypt_nt_enc(nonce->cuid, nonce->nt_enc, *key);
    if(is_weak && !crypto1_is_weak_prng_nonce(nt_enc_plain)) {
        return false;
    }
    return crypto1_nonce_matches_encrypted_parity_bits(
        nt_enc_plain, nt_enc_plain ^ nonce->nt_enc, nonce->par);
}

static MfClassicKey make_key(uint64_t val) {
    MfClassicKey key;
    bit_lib_num_to_bytes_be(val, sizeof(MfClassicKey), key.data);
    return key;
}

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

static void collect_test_keys(
    const MfClassicNestedNonce* nonce,
    MfClassicKey* matching,
    size_t match_target,
    MfClassicKey* non_matching,
    size_t non_match_target) {
    size_t m = 0;
    size_t nm = 0;
    for(uint64_t v = 0xA00000000001ULL; m < match_target || nm < non_match_target; v++) {
        MfClassicKey k = make_key(v);
        if(key_matches_nonce(&k, nonce, false)) {
            if(m < match_target) matching[m++] = k;
        } else {
            if(nm < non_match_target) non_matching[nm++] = k;
        }
    }
}

static void test_fresh_multi_resume_and_eof(void) {
    MfClassicNestedNonce nonce = {.cuid = 0x12345678, .nt_enc = 0x87654321, .par = 0x0E};
    MfClassicNestedNonceArray nonce_array = {.nonces = &nonce, .count = 1};

    MfClassicKey matching[4];
    MfClassicKey non_matching[4];
    collect_test_keys(&nonce, matching, 4, non_matching, 4);

    // matching[1] is intentionally the LAST key in user_dict to test EOF transition
    const MfClassicKey user_keys[] = {non_matching[0], matching[0], non_matching[1], matching[1]};
    const MfClassicKey sys_keys[] = {matching[2], non_matching[2], matching[3], non_matching[3]};

    KeysDict* user_dict = test_dict_alloc_from_keys(user_keys, 4);
    KeysDict* sys_dict = test_dict_alloc_from_keys(sys_keys, 4);

    MfClassicPollerDictAttackContext ctx = {0};
    ctx.nested_phase = MfClassicNestedPhaseDictAttack;

    // Fresh search -> matching[0] in user_dict
    MfClassicKey* cand = mf_classic_poller_search_dicts_for_nonce_key(
        &ctx, &nonce_array, sys_dict, user_dict, false);
    assert(cand != NULL);
    assert(memcmp(cand->data, matching[0].data, sizeof(MfClassicKey)) == 0);
    assert(ctx.nested_dict_index == 0);
    assert(user_dict->rewind_count == 1);
    assert(sys_dict->rewind_count == 1);
    assert(user_dict->read_key_calls == 2);
    assert(sys_dict->read_key_calls == 0);
    ctx.current_key = *cand;
    free(cand);

    // Resume within user_dict -> matching[1] (last key in user_dict), no rewind
    ctx.nested_phase = MfClassicNestedPhaseDictAttackResume;
    cand = mf_classic_poller_search_dicts_for_nonce_key(
        &ctx, &nonce_array, sys_dict, user_dict, false);
    assert(cand != NULL);
    assert(memcmp(cand->data, matching[1].data, sizeof(MfClassicKey)) == 0);
    assert(ctx.nested_dict_index == 0);
    assert(user_dict->rewind_count == 1);
    assert(sys_dict->rewind_count == 1);
    assert(user_dict->read_key_calls == 4);
    assert(sys_dict->read_key_calls == 0);
    ctx.current_key = *cand;
    free(cand);

    // Resume across user_dict EOF -> matching[2] at byte 0 of system_dict
    cand = mf_classic_poller_search_dicts_for_nonce_key(
        &ctx, &nonce_array, sys_dict, user_dict, false);
    assert(cand != NULL);
    assert(memcmp(cand->data, matching[2].data, sizeof(MfClassicKey)) == 0);
    assert(ctx.nested_dict_index == 1);
    assert(user_dict->rewind_count == 1);
    assert(sys_dict->rewind_count == 1);
    assert(user_dict->read_key_calls == 5); // 4 keys + 1 EOF probe
    assert(sys_dict->read_key_calls == 1);
    ctx.current_key = *cand;
    free(cand);

    // Resume within system_dict -> matching[3], user_dict untouched
    cand = mf_classic_poller_search_dicts_for_nonce_key(
        &ctx, &nonce_array, sys_dict, user_dict, false);
    assert(cand != NULL);
    assert(memcmp(cand->data, matching[3].data, sizeof(MfClassicKey)) == 0);
    assert(ctx.nested_dict_index == 1);
    assert(user_dict->read_key_calls == 5);
    assert(sys_dict->read_key_calls == 3);
    ctx.current_key = *cand;
    free(cand);

    // Resume past system_dict EOF -> NULL
    cand = mf_classic_poller_search_dicts_for_nonce_key(
        &ctx, &nonce_array, sys_dict, user_dict, false);
    assert(cand == NULL);
    assert(ctx.nested_dict_index == 2);
    assert(sys_dict->read_key_calls == 5); // 4 keys + 1 EOF probe

    // Extra resume after exhaustion returns NULL immediately with zero reads
    cand = mf_classic_poller_search_dicts_for_nonce_key(
        &ctx, &nonce_array, sys_dict, user_dict, false);
    assert(cand == NULL);
    assert(user_dict->read_key_calls == 5);
    assert(sys_dict->read_key_calls == 5);

    // Fresh search after exhaustion rewinds both dictionaries
    ctx.nested_phase = MfClassicNestedPhaseDictAttack;
    cand = mf_classic_poller_search_dicts_for_nonce_key(
        &ctx, &nonce_array, sys_dict, user_dict, false);
    assert(cand != NULL);
    assert(memcmp(cand->data, matching[0].data, sizeof(MfClassicKey)) == 0);
    assert(ctx.nested_dict_index == 0);
    assert(user_dict->rewind_count == 2);
    assert(sys_dict->rewind_count == 2);
    free(cand);

    test_dict_free(user_dict);
    test_dict_free(sys_dict);
}

static void test_missing_dicts(void) {
    MfClassicNestedNonce nonce = {.cuid = 0x12345678, .nt_enc = 0x87654321, .par = 0x0E};
    MfClassicNestedNonceArray nonce_array = {.nonces = &nonce, .count = 1};

    MfClassicKey matching[2];
    MfClassicKey non_matching[2];
    collect_test_keys(&nonce, matching, 2, non_matching, 2);

    const MfClassicKey keys[] = {non_matching[0], matching[0], non_matching[1], matching[1]};
    KeysDict* sys_dict = test_dict_alloc_from_keys(keys, 4);
    KeysDict* user_dict = test_dict_alloc_from_keys(keys, 4);

    // Missing user_dict (NULL)
    MfClassicPollerDictAttackContext ctx = {0};
    ctx.nested_phase = MfClassicNestedPhaseDictAttack;
    MfClassicKey* cand =
        mf_classic_poller_search_dicts_for_nonce_key(&ctx, &nonce_array, sys_dict, NULL, false);
    assert(cand != NULL);
    assert(memcmp(cand->data, matching[0].data, sizeof(MfClassicKey)) == 0);
    assert(ctx.nested_dict_index == 1);
    free(cand);

    ctx.nested_phase = MfClassicNestedPhaseDictAttackResume;
    cand = mf_classic_poller_search_dicts_for_nonce_key(&ctx, &nonce_array, sys_dict, NULL, false);
    assert(cand != NULL);
    assert(memcmp(cand->data, matching[1].data, sizeof(MfClassicKey)) == 0);
    assert(sys_dict->rewind_count == 1);
    free(cand);

    cand = mf_classic_poller_search_dicts_for_nonce_key(&ctx, &nonce_array, sys_dict, NULL, false);
    assert(cand == NULL);

    // Missing system_dict (NULL)
    ctx.nested_phase = MfClassicNestedPhaseDictAttack;
    cand =
        mf_classic_poller_search_dicts_for_nonce_key(&ctx, &nonce_array, NULL, user_dict, false);
    assert(cand != NULL);
    assert(memcmp(cand->data, matching[0].data, sizeof(MfClassicKey)) == 0);
    assert(ctx.nested_dict_index == 0);
    free(cand);

    ctx.nested_phase = MfClassicNestedPhaseDictAttackResume;
    cand =
        mf_classic_poller_search_dicts_for_nonce_key(&ctx, &nonce_array, NULL, user_dict, false);
    assert(cand != NULL);
    assert(memcmp(cand->data, matching[1].data, sizeof(MfClassicKey)) == 0);
    free(cand);

    cand =
        mf_classic_poller_search_dicts_for_nonce_key(&ctx, &nonce_array, NULL, user_dict, false);
    assert(cand == NULL);

    // Both NULL
    ctx.nested_phase = MfClassicNestedPhaseDictAttack;
    cand = mf_classic_poller_search_dicts_for_nonce_key(&ctx, &nonce_array, NULL, NULL, false);
    assert(cand == NULL);

    test_dict_free(sys_dict);
    test_dict_free(user_dict);
}

static void test_duplicate_keys(void) {
    MfClassicNestedNonce nonce = {.cuid = 0x12345678, .nt_enc = 0x87654321, .par = 0x0E};
    MfClassicNestedNonceArray nonce_array = {.nonces = &nonce, .count = 1};

    MfClassicKey matching[2];
    MfClassicKey non_matching[1];
    collect_test_keys(&nonce, matching, 2, non_matching, 1);

    const MfClassicKey user_keys[] = {matching[0], matching[0]};
    const MfClassicKey sys_keys[] = {matching[0], matching[1]};

    KeysDict* user_dict = test_dict_alloc_from_keys(user_keys, 2);
    KeysDict* sys_dict = test_dict_alloc_from_keys(sys_keys, 2);

    const MfClassicKey* expected[] = {&matching[0], &matching[0], &matching[0], &matching[1]};
    MfClassicPollerDictAttackContext ctx = {0};
    ctx.nested_phase = MfClassicNestedPhaseDictAttack;

    for(size_t i = 0; i < 4; i++) {
        MfClassicKey* cand = mf_classic_poller_search_dicts_for_nonce_key(
            &ctx, &nonce_array, sys_dict, user_dict, false);
        assert(cand != NULL);
        assert(memcmp(cand->data, expected[i]->data, sizeof(MfClassicKey)) == 0);
        ctx.current_key = *cand;
        free(cand);
        ctx.nested_phase = MfClassicNestedPhaseDictAttackResume;
    }

    MfClassicKey* cand = mf_classic_poller_search_dicts_for_nonce_key(
        &ctx, &nonce_array, sys_dict, user_dict, false);
    assert(cand == NULL);
    assert(user_dict->rewind_count == 1);
    assert(sys_dict->rewind_count == 1);

    test_dict_free(user_dict);
    test_dict_free(sys_dict);
}

static void test_benchmark_single_pass_vs_resumes(void) {
    MfClassicNestedNonce nonce = {.cuid = 0x12345678, .nt_enc = 0x87654321, .par = 0x0E};
    MfClassicNestedNonceArray nonce_array = {.nonces = &nonce, .count = 1};

    // Match mf_classic_dict.nfc scale (2,475 keys)
    const size_t n_keys = 2475;
    MfClassicKey* keys = malloc(n_keys * sizeof(MfClassicKey));
    assert(keys != NULL);

    size_t expected_matches = 0;
    for(size_t i = 0; i < n_keys; i++) {
        keys[i] = make_key(0xB00000000001ULL + i);
        if(key_matches_nonce(&keys[i], &nonce, false)) {
            expected_matches++;
        }
    }
    assert(expected_matches > 200);

    KeysDict* sys_dict = test_dict_alloc_from_keys(keys, n_keys);
    test_dict_reset_counters(sys_dict);

    MfClassicPollerDictAttackContext ctx = {0};
    ctx.nested_phase = MfClassicNestedPhaseDictAttack;

    double t0 = now_ms();
    size_t observed = 0;
    uint64_t prev_val = 0;
    MfClassicKey* cand;
    while((cand = mf_classic_poller_search_dicts_for_nonce_key(
               &ctx, &nonce_array, sys_dict, NULL, false)) != NULL) {
        uint64_t val = bit_lib_bytes_to_num_be(cand->data, sizeof(MfClassicKey));
        assert(val > prev_val); // Strictly forward: never revisits prior keys
        prev_val = val;
        ctx.current_key = *cand;
        free(cand);
        observed++;
        ctx.nested_phase = MfClassicNestedPhaseDictAttackResume;
    }
    double elapsed_ms = now_ms() - t0;

    assert(observed == expected_matches);
    assert(sys_dict->rewind_count == 1);
    // Single forward pass: exactly n_keys reads + 1 EOF read
    assert(sys_dict->read_key_calls == n_keys + 1);

    printf(
        "nfc_nested_dict_cursor: PASS (%zu keys, %zu resumes, %zu rewinds, %zu key reads, %.3f ms)\n",
        n_keys,
        observed,
        sys_dict->rewind_count,
        sys_dict->read_key_calls,
        elapsed_ms);

    test_dict_free(sys_dict);
    free(keys);
}

static void test_batch_multi_target_and_pruning(void) {
    const uint32_t cuid = 0x12345678;
    const MfClassicNestedNonce nonce_a = {.cuid = cuid, .nt_enc = 0x87654321, .par = 0x0E};
    const MfClassicNestedNonce nonce_b = {.cuid = cuid, .nt_enc = 0x13579BDF, .par = 0x05};

    // Find a key matching nonce_a (and not nonce_b), a key matching nonce_b (and not nonce_a),
    // and non-matching filler keys.
    MfClassicKey key_a = {};
    MfClassicKey key_b = {};
    MfClassicKey filler[3] = {};
    bool found_a = false;
    bool found_b = false;
    size_t filler_n = 0;

    for(uint64_t v = 0xC00000000001ULL; !found_a || !found_b || filler_n < 3; v++) {
        MfClassicKey k = make_key(v);
        bool ma = key_matches_nonce(&k, &nonce_a, false);
        bool mb = key_matches_nonce(&k, &nonce_b, false);
        if(ma && !mb && !found_a) {
            key_a = k;
            found_a = true;
        } else if(mb && !ma && !found_b) {
            key_b = k;
            found_b = true;
        } else if(!ma && !mb && filler_n < 3) {
            filler[filler_n++] = k;
        }
    }

    // Batch targets in ascending (sector, key_type) order:
    //   idx 0: (sector 1, KeyA) -> nonce_a
    //   idx 1: (sector 3, KeyB) -> nonce_b
    //   idx 2: (sector 5, KeyA) -> nonce_a (shares key_a with idx 0)
    MfClassicNestedDictBatch batch = {0};
    assert(mf_classic_nested_dict_batch_init(&batch, cuid, 8, false));
    assert(mf_classic_nested_dict_batch_add_nonce(
        &batch, 1, MfClassicKeyTypeA, nonce_a.nt_enc, nonce_a.par));
    assert(mf_classic_nested_dict_batch_add_nonce(
        &batch, 3, MfClassicKeyTypeB, nonce_b.nt_enc, nonce_b.par));
    assert(mf_classic_nested_dict_batch_add_nonce(
        &batch, 5, MfClassicKeyTypeA, nonce_a.nt_enc, nonce_a.par));
    assert(batch.target_count == 3);

    // user_dict has key_a; system_dict has key_b followed by trailing filler
    const MfClassicKey user_keys[] = {filler[0], key_a};
    const MfClassicKey sys_keys[] = {filler[1], key_b, filler[2]};
    KeysDict* user_dict = test_dict_alloc_from_keys(user_keys, 2);
    KeysDict* sys_dict = test_dict_alloc_from_keys(sys_keys, 3);

    MfClassicPollerDictAttackContext ctx = {0};
    ctx.nested_phase = MfClassicNestedPhaseDictAttack;

    // 1. Fresh scan matches key_a and must return lowest matching target (idx 0: sector 1 KeyA)
    MfClassicKey out_key = {};
    size_t matched_idx = 99;
    assert(mf_classic_poller_search_dicts_for_nonce_batch(
        &ctx, &batch, sys_dict, user_dict, false, &out_key, &matched_idx));
    assert(memcmp(out_key.data, key_a.data, sizeof(MfClassicKey)) == 0);
    assert(matched_idx == 0);
    assert(batch.targets[matched_idx].sector == 1);
    assert(batch.targets[matched_idx].key_type == MfClassicKeyTypeA);
    assert(user_dict->rewind_count == 1);
    assert(sys_dict->rewind_count == 1);

    // Simulate KeyReuse resolving both idx 0 (sector 1 KeyA) and idx 2 (sector 5 KeyA)
    batch.targets[0].resolved = true;
    batch.targets[2].resolved = true;

    // 2. Resume crosses user_dict EOF into system_dict without rewinding and matches idx 1
    ctx.nested_phase = MfClassicNestedPhaseDictAttackResume;
    assert(mf_classic_poller_search_dicts_for_nonce_batch(
        &ctx, &batch, sys_dict, user_dict, false, &out_key, &matched_idx));
    assert(memcmp(out_key.data, key_b.data, sizeof(MfClassicKey)) == 0);
    assert(matched_idx == 1);
    assert(batch.targets[matched_idx].sector == 3);
    assert(batch.targets[matched_idx].key_type == MfClassicKeyTypeB);
    assert(user_dict->rewind_count == 1);
    assert(sys_dict->rewind_count == 1);
    assert(sys_dict->read_key_calls == 2);

    // Mark remaining target resolved -> next resume must early-exit with zero reads (does not read filler[2])
    batch.targets[1].resolved = true;
    assert(!mf_classic_poller_search_dicts_for_nonce_batch(
        &ctx, &batch, sys_dict, user_dict, false, &out_key, &matched_idx));
    assert(sys_dict->read_key_calls == 2);

    mf_classic_nested_dict_batch_free(&batch);
    test_dict_free(user_dict);
    test_dict_free(sys_dict);
}

static void test_batch_false_positive_resume_no_rewind(void) {
    const uint32_t cuid = 0x12345678;
    const MfClassicNestedNonce nonce = {.cuid = cuid, .nt_enc = 0x87654321, .par = 0x0E};

    MfClassicKey matching[3];
    MfClassicKey non_matching[2];
    collect_test_keys(&nonce, matching, 3, non_matching, 2);

    MfClassicNestedDictBatch batch = {0};
    assert(mf_classic_nested_dict_batch_init(&batch, cuid, 4, false));
    assert(mf_classic_nested_dict_batch_add_nonce(
        &batch, 2, MfClassicKeyTypeA, nonce.nt_enc, nonce.par));

    const MfClassicKey sys_keys[] = {
        non_matching[0], matching[0], matching[1], non_matching[1], matching[2]};
    KeysDict* sys_dict = test_dict_alloc_from_keys(sys_keys, 5);

    MfClassicPollerDictAttackContext ctx = {0};
    ctx.nested_phase = MfClassicNestedPhaseDictAttack;

    MfClassicKey out_key = {};
    size_t matched_idx = 99;

    // matching[0] and matching[1] are treated as false positives (target stays unresolved)
    for(size_t i = 0; i < 3; i++) {
        assert(mf_classic_poller_search_dicts_for_nonce_batch(
            &ctx, &batch, sys_dict, NULL, false, &out_key, &matched_idx));
        assert(memcmp(out_key.data, matching[i].data, sizeof(MfClassicKey)) == 0);
        assert(matched_idx == 0);
        assert(sys_dict->rewind_count == 1);
        ctx.nested_phase = MfClassicNestedPhaseDictAttackResume;
    }

    // Exhausted after matching[2] -> returns false with 1 rewind total and 6 reads (5 keys + EOF)
    assert(!mf_classic_poller_search_dicts_for_nonce_batch(
        &ctx, &batch, sys_dict, NULL, false, &out_key, &matched_idx));
    assert(sys_dict->rewind_count == 1);
    assert(sys_dict->read_key_calls == 6);

    mf_classic_nested_dict_batch_free(&batch);
    test_dict_free(sys_dict);
}

static void test_benchmark_single_pass_vs_per_target(void) {
    // 4K card scale: 40 sectors * 2 keys = 80 targets, 2,475-key system dictionary
    const uint8_t sectors_total = 40;
    const size_t n_targets = (size_t)sectors_total * 2;
    const size_t n_keys = 2475;
    const uint32_t cuid = 0x12345678;

    MfClassicKey* keys = malloc(n_keys * sizeof(MfClassicKey));
    assert(keys != NULL);
    for(size_t i = 0; i < n_keys; i++) {
        keys[i] = make_key(0xD00000000001ULL + i);
    }

    // Build 80 distinct weak-PRNG target nonces (1 per (sector, key_type))
    MfClassicNestedNonce* target_nonces = calloc(n_targets, sizeof(MfClassicNestedNonce));
    assert(target_nonces != NULL);
    for(size_t t = 0; t < n_targets; t++) {
        target_nonces[t].cuid = cuid;
        target_nonces[t].nt_enc = 0x87654321u ^ (uint32_t)(t * 0x01010101u);
        target_nonces[t].par = (uint8_t)((t * 5u + 3u) & 0x0Fu);
    }

    KeysDict* sys_dict = test_dict_alloc_from_keys(keys, n_keys);

    // BEFORE: per-target rescan calling mf_classic_poller_search_dicts_for_nonce_key 80 times
    test_dict_reset_counters(sys_dict);
    double t0 = now_ms();
    size_t before_candidates = 0;
    for(size_t t = 0; t < n_targets; t++) {
        MfClassicNestedNonceArray arr = {.nonces = &target_nonces[t], .count = 1};
        MfClassicPollerDictAttackContext ctx = {0};
        ctx.nested_phase = MfClassicNestedPhaseDictAttack;
        MfClassicKey* cand = NULL;
        while((cand = mf_classic_poller_search_dicts_for_nonce_key(
                   &ctx, &arr, sys_dict, NULL, true)) != NULL) {
            before_candidates++;
            free(cand);
            ctx.nested_phase = MfClassicNestedPhaseDictAttackResume;
        }
    }
    double before_ms = now_ms() - t0;
    size_t before_rewinds = sys_dict->rewind_count;
    size_t before_reads = sys_dict->read_key_calls;

    // AFTER: single-pass batch scan across all 80 targets
    MfClassicNestedDictBatch batch = {0};
    assert(mf_classic_nested_dict_batch_init(&batch, cuid, sectors_total, true));
    for(size_t t = 0; t < n_targets; t++) {
        uint8_t sector = (uint8_t)(t / 2);
        MfClassicKeyType key_type = (t % 2 == 0) ? MfClassicKeyTypeA : MfClassicKeyTypeB;
        assert(mf_classic_nested_dict_batch_add_nonce(
            &batch, sector, key_type, target_nonces[t].nt_enc, target_nonces[t].par));
    }

    test_dict_reset_counters(sys_dict);
    double t1 = now_ms();
    size_t after_candidates = 0;
    MfClassicPollerDictAttackContext batch_ctx = {0};
    batch_ctx.nested_phase = MfClassicNestedPhaseDictAttack;
    MfClassicKey out_key = {};
    size_t matched_idx = 0;
    while(mf_classic_poller_search_dicts_for_nonce_batch(
        &batch_ctx, &batch, sys_dict, NULL, true, &out_key, &matched_idx)) {
        after_candidates++;
        batch_ctx.nested_phase = MfClassicNestedPhaseDictAttackResume;
    }
    double after_ms = now_ms() - t1;
    size_t after_rewinds = sys_dict->rewind_count;
    size_t after_reads = sys_dict->read_key_calls;

    assert(before_rewinds == n_targets);
    assert(before_reads == n_targets * (n_keys + 1));
    assert(after_rewinds == 1);
    assert(after_reads == n_keys + 1);

    printf(
        "BENCH nested 4K (%zu targets, %zu keys):\n"
        "  BEFORE (per-target rescan): rewinds=%zu | key_reads=%zu | candidates=%zu | %.3f ms\n"
        "  AFTER  (single-pass batch): rewinds=%zu | key_reads=%zu | candidates=%zu | %.3f ms\n",
        n_targets,
        n_keys,
        before_rewinds,
        before_reads,
        before_candidates,
        before_ms,
        after_rewinds,
        after_reads,
        after_candidates,
        after_ms);

    mf_classic_nested_dict_batch_free(&batch);
    test_dict_free(sys_dict);
    free(target_nonces);
    free(keys);
}

int main(void) {
    test_fresh_multi_resume_and_eof();
    test_missing_dicts();
    test_duplicate_keys();
    test_benchmark_single_pass_vs_resumes();
    test_batch_multi_target_and_pruning();
    test_batch_false_positive_resume_no_rewind();
    test_benchmark_single_pass_vs_per_target();
    return 0;
}
