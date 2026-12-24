/* Host regression test for MIFARE Classic poller read-sector-blocks and activation recovery. */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <furi.h>
#include <lib/nfc/protocols/mf_classic/mf_classic_poller_i.h>

/* ---- External functions under test from mf_classic_poller.c ---- */
extern MfClassicPoller* mf_classic_poller_alloc(Iso14443_3aPoller* iso14443_3a_poller);
extern void mf_classic_poller_free(MfClassicPoller* instance);
extern NfcCommand mf_classic_poller_handler_request_read_sector_blocks(MfClassicPoller* instance);
extern NfcCommand mf_classic_poller_run(NfcGenericEvent event, void* context);

/* ---- Mock state ---- */
static struct {
    size_t auth_calls;
    size_t read_calls;
    size_t halt_calls;
    MfClassicError auth_return;
    MfClassicError read_return_by_block[16];
    uint8_t last_auth_block;
    size_t card_detected_events;
    size_t card_lost_events;
    NfcCommand card_lost_callback_return;
} mock;

static void mock_reset(void) {
    memset(&mock, 0, sizeof(mock));
    mock.auth_return = MfClassicErrorNone;
    mock.card_lost_callback_return = NfcCommandContinue;
}

/* ---- Minimal stubs required by mf_classic_poller.c ---- */
MfClassicData* mf_classic_alloc(void) {
    MfClassicData* data = calloc(1, sizeof(MfClassicData));
    assert(data);
    return data;
}

void mf_classic_free(MfClassicData* data) {
    free(data);
}

uint8_t mf_classic_get_sector_trailer_num_by_sector(uint8_t sector) {
    return (uint8_t)(sector * 4 + 3);
}

uint8_t mf_classic_get_first_block_num_of_sector(uint8_t sector) {
    return (uint8_t)(sector * 4);
}

bool mf_classic_is_key_found(
    const MfClassicData* data,
    uint8_t sector_num,
    MfClassicKeyType key_type) {
    if(key_type == MfClassicKeyTypeA) {
        return FURI_BIT(data->key_a_mask, sector_num) != 0;
    }
    return FURI_BIT(data->key_b_mask, sector_num) != 0;
}

void mf_classic_set_key_found(
    MfClassicData* data,
    uint8_t sector_num,
    MfClassicKeyType key_type,
    uint64_t key) {
    (void)key;
    if(key_type == MfClassicKeyTypeA) {
        FURI_BIT_SET(data->key_a_mask, sector_num);
    } else {
        FURI_BIT_SET(data->key_b_mask, sector_num);
    }
}

bool mf_classic_is_block_read(const MfClassicData* data, uint8_t block_num) {
    return (data->block_read_mask[block_num / 32] & (1U << (block_num % 32))) != 0;
}

void mf_classic_set_block_read(MfClassicData* data, uint8_t block_num, MfClassicBlock* block_data) {
    data->block_read_mask[block_num / 32] |= (1U << (block_num % 32));
    data->block[block_num] = *block_data;
}

bool mf_classic_is_sector_trailer(uint8_t block_num) {
    return (block_num % 4) == 3;
}

bool mf_classic_is_allowed_access(
    MfClassicData* data,
    uint8_t block_num,
    MfClassicKeyType key_type,
    MfClassicAction action) {
    (void)data;
    (void)block_num;
    (void)key_type;
    (void)action;
    return false;
}

MfClassicError mf_classic_poller_auth(
    MfClassicPoller* instance,
    uint8_t block_num,
    MfClassicKey* key,
    MfClassicKeyType key_type,
    MfClassicAuthContext* data,
    bool backdoor_auth) {
    (void)instance;
    (void)key;
    (void)key_type;
    (void)data;
    (void)backdoor_auth;
    mock.auth_calls++;
    mock.last_auth_block = block_num;
    return mock.auth_return;
}

MfClassicError mf_classic_poller_read_block(
    MfClassicPoller* instance,
    uint8_t block_num,
    MfClassicBlock* data) {
    (void)instance;
    mock.read_calls++;
    memset(data, 0xAB, sizeof(*data));
    if(block_num < 16) {
        return mock.read_return_by_block[block_num];
    }
    return MfClassicErrorNone;
}

MfClassicError mf_classic_poller_halt(MfClassicPoller* instance) {
    (void)instance;
    mock.halt_calls++;
    return MfClassicErrorNone;
}

/* Unused stubs referenced by other handlers in mf_classic_poller.c */
MfClassicError mf_classic_poller_auth_nested(
    MfClassicPoller* instance,
    uint8_t block_num,
    MfClassicKey* key,
    MfClassicKeyType key_type,
    MfClassicAuthContext* data,
    bool backdoor_auth,
    bool early_ret) {
    (void)instance;
    (void)block_num;
    (void)key;
    (void)key_type;
    (void)data;
    (void)backdoor_auth;
    (void)early_ret;
    return MfClassicErrorNone;
}

MfClassicError mf_classic_poller_get_nt(
    MfClassicPoller* instance,
    uint8_t block_num,
    MfClassicKeyType key_type,
    MfClassicNt* nt,
    bool backdoor_auth) {
    (void)instance;
    (void)block_num;
    (void)key_type;
    (void)nt;
    (void)backdoor_auth;
    return MfClassicErrorNone;
}

MfClassicError mf_classic_poller_get_nt_nested(
    MfClassicPoller* instance,
    uint8_t block_num,
    MfClassicKeyType key_type,
    MfClassicNt* nt,
    bool backdoor_auth) {
    (void)instance;
    (void)block_num;
    (void)key_type;
    (void)nt;
    (void)backdoor_auth;
    return MfClassicErrorNone;
}

MfClassicError mf_classic_poller_write_block(
    MfClassicPoller* instance,
    uint8_t block_num,
    MfClassicBlock* data) {
    (void)instance;
    (void)block_num;
    (void)data;
    return MfClassicErrorNone;
}

MfClassicError mf_classic_poller_value_cmd(
    MfClassicPoller* instance,
    uint8_t block_num,
    MfClassicValueCommand cmd,
    int32_t data) {
    (void)instance;
    (void)block_num;
    (void)cmd;
    (void)data;
    return MfClassicErrorNone;
}

MfClassicError mf_classic_poller_value_transfer(MfClassicPoller* instance, uint8_t block_num) {
    (void)instance;
    (void)block_num;
    return MfClassicErrorNone;
}

MfClassicError
    mf_classic_poller_detect_type_check(MfClassicPoller* instance, MfClassicType* type) {
    (void)instance;
    (void)type;
    return MfClassicErrorNone;
}

void mf_classic_get_read_sectors_and_keys(
    const MfClassicData* data,
    uint8_t* sectors_read,
    uint8_t* keys_found) {
    (void)data;
    if(sectors_read) *sectors_read = 0;
    if(keys_found) *keys_found = 0;
}

uint8_t mf_classic_get_total_sectors_num(MfClassicType type) {
    (void)type;
    return 16;
}

uint8_t mf_classic_get_blocks_num_in_sector(uint8_t sector) {
    (void)sector;
    return 4;
}

bool mf_classic_is_sector_read(const MfClassicData* data, uint8_t sector_num) {
    (void)data;
    (void)sector_num;
    return false;
}

bool mf_classic_is_card_read(const MfClassicData* data) {
    (void)data;
    return false;
}

void mf_classic_set_sector_trailer_read(
    MfClassicData* data,
    uint8_t sector_num,
    MfClassicSectorTrailer* sec_tr) {
    (void)data;
    (void)sector_num;
    (void)sec_tr;
}

MfClassicKey mf_classic_get_key_found(
    const MfClassicData* data,
    uint8_t sector_num,
    MfClassicKeyType key_type) {
    (void)data;
    (void)sector_num;
    (void)key_type;
    MfClassicKey k = {};
    return k;
}

void mf_classic_copy(MfClassicData* data, const MfClassicData* other) {
    (void)data;
    (void)other;
}

void mf_classic_reset(MfClassicData* data) {
    (void)data;
}

uint8_t mf_classic_get_sector_by_block(uint8_t block_num) {
    return block_num / 4;
}

bool mf_classic_is_value_block(MfClassicSectorTrailer* sec_tr, uint8_t block_num) {
    (void)sec_tr;
    (void)block_num;
    return false;
}

bool mf_classic_block_to_value(const MfClassicBlock* block, int32_t* value, uint8_t* addr) {
    (void)block;
    (void)value;
    (void)addr;
    return false;
}

void mf_classic_value_to_block(int32_t value, uint8_t addr, MfClassicBlock* block) {
    (void)value;
    (void)addr;
    (void)block;
}

const uint8_t* mf_classic_get_uid(const MfClassicData* data, size_t* uid_len) {
    (void)data;
    if(uid_len) *uid_len = 4;
    static const uint8_t uid[4] = {0x11, 0x22, 0x33, 0x44};
    return uid;
}

const Iso14443_3aData* iso14443_3a_poller_get_data(Iso14443_3aPoller* instance) {
    (void)instance;
    static Iso14443_3aData d = {};
    return &d;
}

Iso14443_3aError iso14443_3a_poller_send_standard_frame(
    Iso14443_3aPoller* instance,
    const BitBuffer* tx_buffer,
    BitBuffer* rx_buffer,
    uint32_t fwt) {
    (void)instance;
    (void)tx_buffer;
    (void)rx_buffer;
    (void)fwt;
    return Iso14443_3aErrorNone;
}

Iso14443_3aError iso14443_3a_poller_halt(Iso14443_3aPoller* instance) {
    (void)instance;
    return Iso14443_3aErrorNone;
}

void iso14443_3a_copy(Iso14443_3aData* data, const Iso14443_3aData* other) {
    (void)data;
    (void)other;
}

void furi_delay_ms(uint32_t ms) {
    (void)ms;
}

void* furi_record_open(const char* name) {
    (void)name;
    return NULL;
}

void furi_record_close(const char* name) {
    (void)name;
}

FuriString* furi_string_alloc(void) {
    return NULL;
}

void furi_string_free(FuriString* str) {
    (void)str;
}

const char* furi_string_get_cstr(const FuriString* str) {
    (void)str;
    return "";
}

void furi_string_printf(FuriString* str, const char* fmt, ...) {
    (void)str;
    (void)fmt;
}

void furi_string_cat_printf(FuriString* str, const char* fmt, ...) {
    (void)str;
    (void)fmt;
}

Stream* buffered_file_stream_alloc(Storage* storage) {
    (void)storage;
    return NULL;
}

bool buffered_file_stream_open(
    Stream* stream,
    const char* path,
    FS_AccessMode access_mode,
    FS_OpenMode open_mode) {
    (void)stream;
    (void)path;
    (void)access_mode;
    (void)open_mode;
    return false;
}

bool buffered_file_stream_close(Stream* stream) {
    (void)stream;
    return true;
}

void stream_free(Stream* stream) {
    (void)stream;
}

size_t stream_write_cstring(Stream* stream, const char* cstr) {
    (void)stream;
    (void)cstr;
    return 0;
}

bool stream_rewind(Stream* stream) {
    (void)stream;
    return true;
}

KeysDict* keys_dict_alloc(const char* path, KeysDictMode mode, size_t key_size) {
    (void)path;
    (void)mode;
    (void)key_size;
    return NULL;
}

void keys_dict_free(KeysDict* instance) {
    (void)instance;
}

bool keys_dict_get_next_key(KeysDict* instance, uint8_t* key, size_t key_size) {
    (void)instance;
    (void)key;
    (void)key_size;
    return false;
}

bool keys_dict_rewind(KeysDict* instance) {
    (void)instance;
    return false;
}

bool keys_dict_is_key_present(KeysDict* instance, const uint8_t* key, size_t key_size) {
    (void)instance;
    (void)key;
    (void)key_size;
    return false;
}

bool keys_dict_add_key(KeysDict* instance, const uint8_t* key, size_t key_size) {
    (void)instance;
    (void)key;
    (void)key_size;
    return false;
}

bool keys_dict_check_presence(const char* path) {
    (void)path;
    return false;
}

bool mf_classic_is_allowed_access_data_block(
    MfClassicSectorTrailer* sec_tr,
    uint8_t block_num,
    MfClassicKeyType key_type,
    MfClassicAction action) {
    (void)sec_tr;
    (void)block_num;
    (void)key_type;
    (void)action;
    return false;
}

MfClassicKey
    mf_classic_get_key(const MfClassicData* data, uint8_t sector_num, MfClassicKeyType key_type) {
    (void)data;
    (void)sector_num;
    (void)key_type;
    MfClassicKey k = {};
    return k;
}

uint32_t iso14443_3a_get_cuid(const Iso14443_3aData* data) {
    (void)data;
    return 0;
}

size_t stream_write_string(Stream* stream, FuriString* string) {
    (void)stream;
    (void)string;
    return 0;
}

/* ---- Test callback for mf_classic_poller_run ---- */
static NfcCommand test_poller_callback(NfcGenericEvent event, void* context) {
    (void)context;
    MfClassicPollerEvent* mfc_event = event.event_data;
    if(mfc_event->type == MfClassicPollerEventTypeCardDetected) {
        mock.card_detected_events++;
    } else if(mfc_event->type == MfClassicPollerEventTypeCardLost) {
        mock.card_lost_events++;
        return mock.card_lost_callback_return;
    } else if(mfc_event->type == MfClassicPollerEventTypeRequestReadSector) {
        mfc_event->data->read_sector_request_data.key_provided = false;
    }
    return NfcCommandContinue;
}

/* ---- Tests ---- */

static void test_auth_failure_skips_remaining_blocks_and_halt(void) {
    mock_reset();
    mock.auth_return = MfClassicErrorAuth;

    Iso14443_3aPoller dummy_iso = {};
    MfClassicPoller* poller = mf_classic_poller_alloc(&dummy_iso);
    poller->state = MfClassicPollerStateReadSectorBlocks;
    poller->mode_ctx.read_ctx.current_sector = 0;
    poller->mode_ctx.read_ctx.current_block = 0;
    poller->mode_ctx.read_ctx.key_type = MfClassicKeyTypeA;
    poller->mode_ctx.read_ctx.auth_passed = false;

    NfcCommand cmd = mf_classic_poller_handler_request_read_sector_blocks(poller);
    assert(cmd == NfcCommandContinue);
    assert(mock.auth_calls == 1);
    assert(mock.read_calls == 0);
    assert(mock.halt_calls == 0);
    assert(poller->state == MfClassicPollerStateRequestReadSector);

    mf_classic_poller_free(poller);
}

static void test_sector_end_halt_only_when_authenticated(void) {
    /* Case A: all 4 blocks succeed -> auth_passed is true at sector end -> 1 HALT */
    mock_reset();
    Iso14443_3aPoller dummy_iso = {};
    MfClassicPoller* poller = mf_classic_poller_alloc(&dummy_iso);
    poller->state = MfClassicPollerStateReadSectorBlocks;
    poller->mode_ctx.read_ctx.current_sector = 0;
    poller->mode_ctx.read_ctx.current_block = 0;
    poller->mode_ctx.read_ctx.key_type = MfClassicKeyTypeA;
    poller->mode_ctx.read_ctx.auth_passed = false;

    for(int i = 0; i < 4; i++) {
        assert(poller->state == MfClassicPollerStateReadSectorBlocks);
        mf_classic_poller_handler_request_read_sector_blocks(poller);
    }
    assert(mock.auth_calls == 1);
    assert(mock.read_calls == 4);
    assert(mock.halt_calls == 1);
    assert(poller->state == MfClassicPollerStateRequestReadSector);
    mf_classic_poller_free(poller);

    /* Case B: last block (block 3) read fails -> read handler halts and clears auth_passed,
       so sector-end must NOT call mf_classic_poller_halt a second time. */
    mock_reset();
    mock.read_return_by_block[3] = MfClassicErrorProtocol;
    poller = mf_classic_poller_alloc(&dummy_iso);
    poller->state = MfClassicPollerStateReadSectorBlocks;
    poller->mode_ctx.read_ctx.current_sector = 0;
    poller->mode_ctx.read_ctx.current_block = 0;
    poller->mode_ctx.read_ctx.key_type = MfClassicKeyTypeA;
    poller->mode_ctx.read_ctx.auth_passed = false;

    for(int i = 0; i < 4; i++) {
        assert(poller->state == MfClassicPollerStateReadSectorBlocks);
        mf_classic_poller_handler_request_read_sector_blocks(poller);
    }
    assert(mock.auth_calls == 1);
    assert(mock.read_calls == 4);
    assert(mock.halt_calls == 1); /* Only the halt from the failed read, not a duplicate! */
    assert(poller->state == MfClassicPollerStateRequestReadSector);
    mf_classic_poller_free(poller);
}

static void test_activation_error_recovery_and_card_lost_threshold(void) {
    mock_reset();
    Iso14443_3aPoller dummy_iso = {};
    MfClassicPoller* poller = mf_classic_poller_alloc(&dummy_iso);
    poller->callback = test_poller_callback;
    poller->context = NULL;
    poller->state = MfClassicPollerStateRequestReadSector;

    Iso14443_3aPollerEvent ready_ev = {.type = Iso14443_3aPollerEventTypeReady};
    Iso14443_3aPollerEvent err_ev = {.type = Iso14443_3aPollerEventTypeError};
    NfcGenericEvent gen_ready = {
        .protocol = NfcProtocolIso14443_3a,
        .event_data = &ready_ev,
        .instance = &dummy_iso,
    };
    NfcGenericEvent gen_err = {
        .protocol = NfcProtocolIso14443_3a,
        .event_data = &err_ev,
        .instance = &dummy_iso,
    };

    /* Initial ready detects card */
    mf_classic_poller_run(gen_ready, poller);
    assert(mock.card_detected_events == 1);
    assert(mock.card_lost_events == 0);
    assert(poller->card_state == MfClassicCardStateDetected);
    assert(poller->activation_errors == 0);

    /* 2 transient activation errors -> NfcCommandReset, no CardLost */
    assert(mf_classic_poller_run(gen_err, poller) == NfcCommandReset);
    assert(mock.card_lost_events == 0);
    assert(poller->activation_errors == 1);

    assert(mf_classic_poller_run(gen_err, poller) == NfcCommandReset);
    assert(mock.card_lost_events == 0);
    assert(poller->activation_errors == 2);

    /* Recovery on Ready resets activation_errors counter */
    poller->state = MfClassicPollerStateRequestReadSector;
    mf_classic_poller_run(gen_ready, poller);
    assert(poller->activation_errors == 0);
    assert(mock.card_lost_events == 0);
    assert(mock.card_detected_events == 1); /* Still detected, no flicker */

    /* 3 consecutive errors emit CardLost on the 3rd and return NfcCommandReset when cb continues */
    assert(mf_classic_poller_run(gen_err, poller) == NfcCommandReset);
    assert(mf_classic_poller_run(gen_err, poller) == NfcCommandReset);
    assert(mock.card_lost_events == 0);
    assert(mf_classic_poller_run(gen_err, poller) == NfcCommandReset);
    assert(mock.card_lost_events == 1);
    assert(poller->card_state == MfClassicCardStateLost);

    /* 4th error does not emit duplicate CardLost and does not overflow counter */
    assert(mf_classic_poller_run(gen_err, poller) == NfcCommandReset);
    assert(mock.card_lost_events == 1);
    assert(poller->activation_errors == 3);

    /* Re-detect card, then verify NfcCommandStop from callback is respected on 3rd error */
    poller->state = MfClassicPollerStateRequestReadSector;
    mf_classic_poller_run(gen_ready, poller);
    assert(mock.card_detected_events == 2);
    assert(poller->activation_errors == 0);

    mock.card_lost_callback_return = NfcCommandStop;
    assert(mf_classic_poller_run(gen_err, poller) == NfcCommandReset);
    assert(mf_classic_poller_run(gen_err, poller) == NfcCommandReset);
    assert(mf_classic_poller_run(gen_err, poller) == NfcCommandStop);
    assert(mock.card_lost_events == 2);

    mf_classic_poller_free(poller);
}

int main(void) {
    test_auth_failure_skips_remaining_blocks_and_halt();
    test_sector_end_halt_only_when_authenticated();
    test_activation_error_recovery_and_card_lost_threshold();
    printf("All mf_classic_poller recovery tests passed.\n");
    return 0;
}
