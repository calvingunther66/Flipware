#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <furi.h>
#include <furi_hal_random.h>
#include <storage/storage.h>
#include <flipper_format/flipper_format.h>
#include <lib/bit_lib/bit_lib.h>
#include <lib/nfc/helpers/crypto1.h>
#include <lib/nfc/helpers/iso14443_crc.h>
#include <lib/nfc/protocols/nfc_listener_base.h>
#include <lib/nfc/protocols/mf_classic/mf_classic_listener_i.h>
#include "applications/main/nfc/nfc_settings.h"

// ---- Stubs for RNG ----

static uint8_t rng_queue[64];
static size_t rng_queue_len = 0;
static size_t rng_queue_pos = 0;
static uint32_t rng_state = 0x13579BDFU;

static void rng_set_queue(const uint8_t* bytes, size_t len) {
    assert(len <= sizeof(rng_queue));
    memcpy(rng_queue, bytes, len);
    rng_queue_len = len;
    rng_queue_pos = 0;
}

static void rng_clear_queue(void) {
    rng_queue_len = 0;
    rng_queue_pos = 0;
}

void furi_hal_random_fill_buf(uint8_t* buf, uint32_t len) {
    for(uint32_t i = 0; i < len; i++) {
        if(rng_queue_pos < rng_queue_len) {
            buf[i] = rng_queue[rng_queue_pos++];
        } else {
            rng_state = rng_state * 1664525U + 1013904223U;
            buf[i] = (uint8_t)(rng_state >> 24);
        }
    }
}

// ---- Stubs for Iso14443_3a listener TX ----

static BitBuffer* last_tx_buf = NULL;
static bool last_tx_custom_parity = false;

Iso14443_3aError
    iso14443_3a_listener_tx(Iso14443_3aListener* instance, const BitBuffer* tx_buffer) {
    assert(instance != NULL);
    bit_buffer_copy(last_tx_buf, tx_buffer);
    last_tx_custom_parity = false;
    return Iso14443_3aErrorNone;
}

Iso14443_3aError iso14443_3a_listener_tx_with_custom_parity(
    Iso14443_3aListener* instance,
    const BitBuffer* tx_buffer) {
    assert(instance != NULL);
    bit_buffer_copy(last_tx_buf, tx_buffer);
    last_tx_custom_parity = true;
    return Iso14443_3aErrorNone;
}

uint32_t iso14443_3a_get_cuid(const Iso14443_3aData* data) {
    assert(data != NULL);
    return bit_lib_bytes_to_num_be(data->uid, 4);
}

// ---- Stubs for MfClassic helpers used by mf_classic_listener.c ----

uint16_t mf_classic_get_total_block_num(MfClassicType type) {
    if(type == MfClassicType1k) return 64;
    if(type == MfClassicType4k) return 256;
    return 20;
}

uint8_t mf_classic_get_sector_by_block(uint8_t block) {
    if(block < 128) return block / 4;
    return 32 + (block - 128) / 16;
}

uint8_t mf_classic_get_sector_trailer_num_by_sector(uint8_t sector) {
    if(sector < 32) return sector * 4 + 3;
    return 128 + (sector - 32) * 16 + 15;
}

MfClassicSectorTrailer*
    mf_classic_get_sector_trailer_by_sector(const MfClassicData* data, uint8_t sector_num) {
    uint8_t trailer = mf_classic_get_sector_trailer_num_by_sector(sector_num);
    return (MfClassicSectorTrailer*)&data->block[trailer];
}

bool mf_classic_is_sector_trailer(uint8_t block) {
    if(block < 128) return (block % 4) == 3;
    return ((block - 128) % 16) == 15;
}

bool mf_classic_is_allowed_access(
    MfClassicData* data,
    uint8_t block_num,
    MfClassicKeyType key_type,
    MfClassicAction action) {
    UNUSED(data);
    UNUSED(block_num);
    UNUSED(key_type);
    UNUSED(action);
    return true;
}

bool mf_classic_block_to_value(const MfClassicBlock* block, int32_t* value, uint8_t* addr) {
    UNUSED(block);
    UNUSED(value);
    UNUSED(addr);
    return false;
}

void mf_classic_value_to_block(int32_t value, uint8_t addr, MfClassicBlock* block) {
    UNUSED(value);
    UNUSED(addr);
    UNUSED(block);
}

// ---- Stubs for Storage & FlipperFormat (for nfc_settings.c) ----

struct Storage {
    int dummy;
};

struct FlipperFormat {
    bool open;
    bool write_mode;
    char filetype[64];
    uint32_t version;
    bool has_prng;
    uint32_t prng_value;
};

static struct Storage fake_storage;
static FS_Error fake_sd_status = FSE_OK;
static bool fake_file_exists = false;
static char fake_file_type[64] = {};
static uint32_t fake_file_version = 0;
static bool fake_file_has_prng = false;
static uint32_t fake_file_prng_value = 0;
static int storage_open_count = 0;

void* furi_record_open(const char* name) {
    assert(strcmp(name, RECORD_STORAGE) == 0);
    storage_open_count++;
    return &fake_storage;
}

void furi_record_close(const char* name) {
    assert(strcmp(name, RECORD_STORAGE) == 0);
    assert(storage_open_count > 0);
    storage_open_count--;
}

FS_Error storage_sd_status(Storage* storage) {
    assert(storage == &fake_storage);
    return fake_sd_status;
}

bool storage_simply_mkdir(Storage* storage, const char* path) {
    assert(storage == &fake_storage);
    assert(path != NULL);
    return true;
}

FlipperFormat* flipper_format_file_alloc(Storage* storage) {
    assert(storage == &fake_storage);
    FlipperFormat* ff = calloc(1, sizeof(FlipperFormat));
    assert(ff != NULL);
    return ff;
}

void flipper_format_free(FlipperFormat* ff) {
    assert(ff != NULL);
    free(ff);
}

bool flipper_format_file_open_existing(FlipperFormat* ff, const char* filename) {
    assert(ff != NULL);
    assert(filename != NULL);
    if(!fake_file_exists) return false;
    ff->open = true;
    ff->write_mode = false;
    strncpy(ff->filetype, fake_file_type, sizeof(ff->filetype) - 1);
    ff->version = fake_file_version;
    ff->has_prng = fake_file_has_prng;
    ff->prng_value = fake_file_prng_value;
    return true;
}

bool flipper_format_file_open_always(FlipperFormat* ff, const char* filename) {
    assert(ff != NULL);
    assert(filename != NULL);
    ff->open = true;
    ff->write_mode = true;
    ff->filetype[0] = '\0';
    ff->version = 0;
    ff->has_prng = false;
    ff->prng_value = 0;
    return true;
}

bool flipper_format_file_close(FlipperFormat* ff) {
    assert(ff != NULL);
    if(ff->open && ff->write_mode) {
        fake_file_exists = true;
        strncpy(fake_file_type, ff->filetype, sizeof(fake_file_type) - 1);
        fake_file_version = ff->version;
        fake_file_has_prng = ff->has_prng;
        fake_file_prng_value = ff->prng_value;
    }
    ff->open = false;
    return true;
}

bool flipper_format_read_header(FlipperFormat* ff, FuriString* filetype, uint32_t* version) {
    if(!ff->open || ff->filetype[0] == '\0') return false;
    furi_string_set(filetype, ff->filetype);
    *version = ff->version;
    return true;
}

bool flipper_format_write_header_cstr(
    FlipperFormat* ff,
    const char* filetype,
    const uint32_t version) {
    if(!ff->open || !ff->write_mode) return false;
    strncpy(ff->filetype, filetype, sizeof(ff->filetype) - 1);
    ff->version = version;
    return true;
}

bool flipper_format_read_uint32(
    FlipperFormat* ff,
    const char* key,
    uint32_t* data,
    const uint16_t data_size) {
    assert(data_size == 1);
    if(!ff->open || strcmp(key, "MfcPrngMode") != 0 || !ff->has_prng) return false;
    *data = ff->prng_value;
    return true;
}

bool flipper_format_write_uint32(
    FlipperFormat* ff,
    const char* key,
    const uint32_t* data,
    const uint16_t data_size) {
    assert(data_size == 1);
    if(!ff->open || !ff->write_mode || strcmp(key, "MfcPrngMode") != 0) return false;
    ff->has_prng = true;
    ff->prng_value = *data;
    return true;
}

// ---- Listener test helpers ----

extern const NfcListenerBase mf_classic_listener;

static MfClassicData* make_test_card(void) {
    MfClassicData* data = calloc(1, sizeof(MfClassicData));
    assert(data != NULL);
    data->iso14443_3a_data = calloc(1, sizeof(Iso14443_3aData));
    assert(data->iso14443_3a_data != NULL);
    data->type = MfClassicType1k;
    data->iso14443_3a_data->uid_len = 4;
    data->iso14443_3a_data->uid[0] = 0xDE;
    data->iso14443_3a_data->uid[1] = 0xAD;
    data->iso14443_3a_data->uid[2] = 0xBE;
    data->iso14443_3a_data->uid[3] = 0xEF;

    // Distinct keys per sector
    for(uint8_t s = 0; s < 16; s++) {
        MfClassicSectorTrailer* tr = mf_classic_get_sector_trailer_by_sector(data, s);
        for(size_t i = 0; i < 6; i++) {
            tr->key_a.data[i] = (uint8_t)(0xA0 + s);
            tr->key_b.data[i] = (uint8_t)(0xB0 + s);
        }
    }
    return data;
}

static void free_test_card(MfClassicData* data) {
    free(data->iso14443_3a_data);
    free(data);
}

static NfcCommand send_rx_frame(MfClassicListener* listener, BitBuffer* rx_buf) {
    Iso14443_3aListenerEventData ev_data = {.buffer = rx_buf};
    Iso14443_3aListenerEvent iso_ev = {
        .type = Iso14443_3aListenerEventTypeReceivedData,
        .data = &ev_data,
    };
    NfcGenericEvent ev = {
        .protocol = NfcProtocolIso14443_3a,
        .event_data = &iso_ev,
    };
    return mf_classic_listener.run(ev, listener);
}

static void send_field_off(MfClassicListener* listener) {
    Iso14443_3aListenerEvent iso_ev = {
        .type = Iso14443_3aListenerEventTypeFieldOff,
        .data = NULL,
    };
    NfcGenericEvent ev = {
        .protocol = NfcProtocolIso14443_3a,
        .event_data = &iso_ev,
    };
    NfcCommand cmd = mf_classic_listener.run(ev, listener);
    assert(cmd == NfcCommandSleep);
}

// Performs a complete plain or nested authentication handshake as a reader.
// Returns the plaintext nt observed (decrypted when nested), and optionally the raw nt_enc.
static uint32_t perform_auth(
    MfClassicListener* listener,
    const MfClassicData* card,
    Crypto1* reader_crypto,
    uint8_t block_num,
    MfClassicKeyType key_type,
    bool nested,
    uint32_t* out_nt_wire) {
    uint8_t sector = mf_classic_get_sector_by_block(block_num);
    MfClassicSectorTrailer* tr = mf_classic_get_sector_trailer_by_sector(card, sector);
    MfClassicKey* key = (key_type == MfClassicKeyTypeA) ? &tr->key_a : &tr->key_b;
    uint64_t key_num = bit_lib_bytes_to_num_be(key->data, sizeof(MfClassicKey));
    uint32_t cuid = iso14443_3a_get_cuid(card->iso14443_3a_data);

    BitBuffer* cmd_plain = bit_buffer_alloc(16);
    BitBuffer* cmd_wire = bit_buffer_alloc(16);
    uint8_t auth_cmd[2] = {
        (key_type == MfClassicKeyTypeA) ? MF_CLASSIC_CMD_AUTH_KEY_A : MF_CLASSIC_CMD_AUTH_KEY_B,
        block_num,
    };
    bit_buffer_copy_bytes(cmd_plain, auth_cmd, sizeof(auth_cmd));

    if(nested) {
        iso14443_crc_append(Iso14443CrcTypeA, cmd_plain);
        crypto1_encrypt(reader_crypto, NULL, cmd_plain, cmd_wire);
    } else {
        bit_buffer_copy(cmd_wire, cmd_plain);
    }

    NfcCommand res = send_rx_frame(listener, cmd_wire);
    assert(res == NfcCommandContinue);
    assert(bit_buffer_get_size_bytes(last_tx_buf) == 4);
    assert(last_tx_custom_parity == nested);

    uint8_t nt_wire_bytes[4] = {};
    bit_buffer_write_bytes(last_tx_buf, nt_wire_bytes, 4);
    uint32_t nt_wire = bit_lib_bytes_to_num_be(nt_wire_bytes, 4);
    if(out_nt_wire) *out_nt_wire = nt_wire;

    // Reader computes {nr, ar} and updates reader_crypto to the new session key
    uint8_t nr[4] = {0x11, 0x22, 0x33, 0x44};
    BitBuffer* nr_ar = bit_buffer_alloc(16);
    crypto1_encrypt_reader_nonce(reader_crypto, key_num, cuid, nt_wire_bytes, nr, nr_ar, nested);

    uint32_t nt_plain = nested ? crypto1_decrypt_nt_enc(cuid, nt_wire, *key) : nt_wire;

    res = send_rx_frame(listener, nr_ar);
    assert(res == NfcCommandContinue);
    assert(bit_buffer_get_size_bytes(last_tx_buf) == 4);
    assert(last_tx_custom_parity == true);

    // Decrypt at from listener and verify against crypto1_prng_successor(nt_plain, 96)
    BitBuffer* at_plain_buf = bit_buffer_alloc(16);
    crypto1_decrypt(reader_crypto, last_tx_buf, at_plain_buf);
    uint8_t at_bytes[4] = {};
    bit_buffer_write_bytes(at_plain_buf, at_bytes, 4);
    uint32_t at_num = bit_lib_bytes_to_num_be(at_bytes, 4);
    assert(at_num == crypto1_prng_successor(nt_plain, 96));

    bit_buffer_free(at_plain_buf);
    bit_buffer_free(nr_ar);
    bit_buffer_free(cmd_wire);
    bit_buffer_free(cmd_plain);

    return nt_plain;
}

// ---- Tests ----

static void test_hard_mode(void) {
    MfClassicData* card = make_test_card();
    struct Iso14443_3aListener iso = {0};
    MfClassicListener* listener = (MfClassicListener*)mf_classic_listener.alloc(&iso, card);
    Crypto1* reader_crypto = crypto1_alloc();

    // Default mode must be Hard
    assert(listener->prng_mode == MfClassicListenerPrngModeHard);

    // Feed a known non-weak 32-bit random nonce
    const uint8_t fixed_rng[8] = {0x12, 0x34, 0x56, 0x78, 0x9A, 0xBC, 0xDE, 0xF0};
    rng_set_queue(fixed_rng, sizeof(fixed_rng));

    uint32_t nt1 = perform_auth(listener, card, reader_crypto, 0, MfClassicKeyTypeA, false, NULL);
    assert(nt1 == 0x12345678U);
    assert(!crypto1_is_weak_prng_nonce(nt1));

    // Nested auth in Hard mode uses next 4 random bytes
    uint32_t nt2 = perform_auth(listener, card, reader_crypto, 4, MfClassicKeyTypeA, true, NULL);
    assert(nt2 == 0x9ABCDEF0U);

    rng_clear_queue();
    crypto1_free(reader_crypto);
    mf_classic_listener.free(listener);
    free_test_card(card);
}

static void test_weak_mode(void) {
    MfClassicData* card = make_test_card();
    struct Iso14443_3aListener iso = {0};
    MfClassicListener* listener = (MfClassicListener*)mf_classic_listener.alloc(&iso, card);
    Crypto1* reader_crypto = crypto1_alloc();

    mf_classic_listener_set_prng_mode(listener, MfClassicListenerPrngModeWeak);

    // First 2 bytes are 0x00, 0x00 -> listener must retry and pick next non-zero 16-bit seed
    const uint8_t zero_then_seed[6] = {0x00, 0x00, 0x34, 0x12, 0x78, 0x56};
    rng_set_queue(zero_then_seed, sizeof(zero_then_seed));

    uint32_t nt1 = perform_auth(listener, card, reader_crypto, 0, MfClassicKeyTypeA, false, NULL);
    assert(nt1 != 0);
    assert(crypto1_is_weak_prng_nonce(nt1));

    // Nested auth must advance deterministically by 16 LFSR steps and stay a valid weak nonce
    uint32_t nt2 = perform_auth(listener, card, reader_crypto, 4, MfClassicKeyTypeA, true, NULL);
    assert(crypto1_is_weak_prng_nonce(nt2));
    assert(nt2 == crypto1_prng_successor(nt1, 16));

    uint32_t nt3 = perform_auth(listener, card, reader_crypto, 8, MfClassicKeyTypeB, true, NULL);
    assert(crypto1_is_weak_prng_nonce(nt3));
    assert(nt3 == crypto1_prng_successor(nt2, 16));

    // FieldOff resets state but preserves Weak PRNG mode, and new plain auth gets a different nonce
    send_field_off(listener);
    assert(listener->prng_mode == MfClassicListenerPrngModeWeak);
    uint32_t nt4 = perform_auth(listener, card, reader_crypto, 0, MfClassicKeyTypeA, false, NULL);
    assert(crypto1_is_weak_prng_nonce(nt4));
    assert(nt4 != nt1);

    rng_clear_queue();
    crypto1_free(reader_crypto);
    mf_classic_listener.free(listener);
    free_test_card(card);
}

static void test_static_mode(void) {
    MfClassicData* card = make_test_card();
    struct Iso14443_3aListener iso = {0};
    MfClassicListener* listener = (MfClassicListener*)mf_classic_listener.alloc(&iso, card);
    Crypto1* reader_crypto = crypto1_alloc();

    mf_classic_listener_set_prng_mode(listener, MfClassicListenerPrngModeStatic);

    uint32_t nt1 = perform_auth(listener, card, reader_crypto, 0, MfClassicKeyTypeA, false, NULL);
    assert(nt1 == 0x01200145U);
    assert(crypto1_is_weak_prng_nonce(nt1));

    // Nested auth across different sectors/keys must still use the exact same static plaintext nt
    uint32_t nt2 = perform_auth(listener, card, reader_crypto, 4, MfClassicKeyTypeA, true, NULL);
    assert(nt2 == 0x01200145U);

    uint32_t nt3 = perform_auth(listener, card, reader_crypto, 8, MfClassicKeyTypeB, true, NULL);
    assert(nt3 == 0x01200145U);

    send_field_off(listener);
    uint32_t nt4 = perform_auth(listener, card, reader_crypto, 0, MfClassicKeyTypeB, false, NULL);
    assert(nt4 == 0x01200145U);

    crypto1_free(reader_crypto);
    mf_classic_listener.free(listener);
    free_test_card(card);
}

static void test_static_encrypted_mode(void) {
    MfClassicData* card = make_test_card();
    struct Iso14443_3aListener iso = {0};
    MfClassicListener* listener = (MfClassicListener*)mf_classic_listener.alloc(&iso, card);
    Crypto1* reader_crypto = crypto1_alloc();

    mf_classic_listener_set_prng_mode(listener, MfClassicListenerPrngModeStaticEncrypted);

    // Plain auth returns constant static plaintext nonce
    uint32_t nt_plain =
        perform_auth(listener, card, reader_crypto, 0, MfClassicKeyTypeA, false, NULL);
    assert(nt_plain == 0x01200145U);

    // Nested auth returns deterministic, weak-PRNG-valid nonce distinct from plain static nonce
    uint32_t nt_enc_wire_1 = 0;
    uint32_t nt_nested_s1_a =
        perform_auth(listener, card, reader_crypto, 4, MfClassicKeyTypeA, true, &nt_enc_wire_1);
    assert(nt_nested_s1_a != nt_plain);
    assert(crypto1_is_weak_prng_nonce(nt_nested_s1_a));

    // Repeating nested auth to the same sector & key type returns identical nt and nt_enc
    uint32_t nt_enc_wire_2 = 0;
    uint32_t nt_nested_s1_a_repeat =
        perform_auth(listener, card, reader_crypto, 4, MfClassicKeyTypeA, true, &nt_enc_wire_2);
    assert(nt_nested_s1_a_repeat == nt_nested_s1_a);
    assert(nt_enc_wire_2 == nt_enc_wire_1);

    // Different key type on same sector produces distinct deterministic nonce
    uint32_t nt_nested_s1_b =
        perform_auth(listener, card, reader_crypto, 4, MfClassicKeyTypeB, true, NULL);
    assert(nt_nested_s1_b != nt_plain);
    assert(nt_nested_s1_b != nt_nested_s1_a);
    assert(crypto1_is_weak_prng_nonce(nt_nested_s1_b));

    // Different sector produces distinct deterministic nonce
    uint32_t nt_nested_s2_a =
        perform_auth(listener, card, reader_crypto, 8, MfClassicKeyTypeA, true, NULL);
    assert(nt_nested_s2_a != nt_plain);
    assert(nt_nested_s2_a != nt_nested_s1_a);
    assert(nt_nested_s2_a != nt_nested_s1_b);
    assert(crypto1_is_weak_prng_nonce(nt_nested_s2_a));

    crypto1_free(reader_crypto);
    mf_classic_listener.free(listener);
    free_test_card(card);
}

static void test_settings_persistence(void) {
    fake_sd_status = FSE_OK;
    fake_file_exists = false;

    NfcSettings* settings = nfc_settings_alloc();
    assert(settings->mfc_prng_mode == MfClassicListenerPrngModeHard);

    // Missing file defaults to Hard
    nfc_settings_load(settings);
    assert(settings->mfc_prng_mode == MfClassicListenerPrngModeHard);

    // Round-trip all 4 modes
    for(uint32_t m = 0; m < MfClassicListenerPrngModeNum; m++) {
        settings->mfc_prng_mode = (MfClassicListenerPrngMode)m;
        assert(nfc_settings_save(settings));

        NfcSettings* reloaded = nfc_settings_alloc();
        nfc_settings_load(reloaded);
        assert(reloaded->mfc_prng_mode == (MfClassicListenerPrngMode)m);
        nfc_settings_free(reloaded);
    }

    // Out-of-range stored value falls back to Hard
    fake_file_prng_value = 99;
    nfc_settings_load(settings);
    assert(settings->mfc_prng_mode == MfClassicListenerPrngModeHard);

    // Wrong file header falls back to Hard
    fake_file_prng_value = MfClassicListenerPrngModeStatic;
    strcpy(fake_file_type, "Wrong Header");
    nfc_settings_load(settings);
    assert(settings->mfc_prng_mode == MfClassicListenerPrngModeHard);

    // SD unavailable: save returns false, load defaults to Hard
    fake_sd_status = FSE_NOT_READY;
    settings->mfc_prng_mode = MfClassicListenerPrngModeWeak;
    assert(!nfc_settings_save(settings));
    nfc_settings_load(settings);
    assert(settings->mfc_prng_mode == MfClassicListenerPrngModeHard);
    fake_sd_status = FSE_OK;

    // Name helpers
    assert(
        strcmp(nfc_settings_get_mfc_prng_mode_name(MfClassicListenerPrngModeHard), "Hard") == 0);
    assert(
        strcmp(nfc_settings_get_mfc_prng_mode_name(MfClassicListenerPrngModeWeak), "Weak") == 0);
    assert(
        strcmp(nfc_settings_get_mfc_prng_mode_name(MfClassicListenerPrngModeStatic), "Static") ==
        0);
    assert(
        strcmp(
            nfc_settings_get_mfc_prng_mode_name(MfClassicListenerPrngModeStaticEncrypted),
            "Static Encrypted") == 0);
    assert(
        strcmp(
            nfc_settings_get_mfc_prng_mode_short_name(MfClassicListenerPrngModeStaticEncrypted),
            "Static Enc") == 0);
    assert(strcmp(nfc_settings_get_mfc_prng_mode_name(MfClassicListenerPrngModeNum), "Hard") == 0);

    nfc_settings_free(settings);
    assert(storage_open_count == 0);
}

int main(void) {
    last_tx_buf = bit_buffer_alloc(64);

    test_hard_mode();
    test_weak_mode();
    test_static_mode();
    test_static_encrypted_mode();
    test_settings_persistence();

    bit_buffer_free(last_tx_buf);
    printf("nfc_mfc_prng: all tests passed\n");
    return 0;
}
