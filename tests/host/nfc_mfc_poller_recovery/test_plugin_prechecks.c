/* Host regression test for Bip, Disney Infinity, and Saflok supported-card plugin prechecks. */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <furi.h>
#include <locale/locale.h>
#include <flipper_application.h>
#include <applications/main/nfc/plugins/supported_cards/nfc_supported_card_plugin.h>
#include <lib/nfc/protocols/mf_classic/mf_classic.h>
#include <lib/nfc/protocols/mf_classic/mf_classic_poller_sync.h>

extern const FlipperAppPluginDescriptor* bip_plugin_ep(void);
extern const FlipperAppPluginDescriptor* disney_infinity_plugin_ep(void);
extern const FlipperAppPluginDescriptor* saflok_plugin_ep(void);
extern void generate_saflok_key(const uint8_t* uid, uint8_t* key);
extern void di_key(const uint8_t* uid, MfClassicKey* key);

struct Nfc {
    int dummy;
};

struct NfcDevice {
    MfClassicData data;
};

static struct {
    size_t auth_calls;
    size_t detect_type_calls;
    size_t read_calls;
    uint8_t last_auth_block;
    MfClassicKey last_auth_key;
    MfClassicKeyType last_auth_key_type;
    MfClassicError auth_return;
    MfClassicType detect_type_value;
    MfClassicError read_return;
    MfClassicDeviceKeys last_read_keys;
    bool card_read_flag;
} mock;

static void mock_reset(void) {
    memset(&mock, 0, sizeof(mock));
    mock.auth_return = MfClassicErrorNone;
    mock.detect_type_value = MfClassicType1k;
    mock.read_return = MfClassicErrorNone;
    mock.card_read_flag = true;
}

/* ---- Deterministic SHA-1 stub for disney_infinity.c ---- */
int mbedtls_sha1(const unsigned char* input, size_t ilen, unsigned char output[20]) {
    uint32_t h = 0x811C9DC5U;
    for(size_t i = 0; i < ilen; i++) {
        h ^= input[i];
        h *= 0x01000193U;
    }
    for(size_t i = 0; i < 20; i++) {
        h ^= (uint32_t)(i * 31U + 7U);
        h *= 0x01000193U;
        output[i] = (uint8_t)(h & 0xFFU);
    }
    return 0;
}

/* ---- Stubs for NFC / MfClassic / Locale / FuriString ---- */
MfClassicData* mf_classic_alloc(void) {
    MfClassicData* data = calloc(1, sizeof(MfClassicData));
    assert(data);
    data->iso14443_3a_data = calloc(1, sizeof(Iso14443_3aData));
    assert(data->iso14443_3a_data);
    return data;
}

void mf_classic_free(MfClassicData* data) {
    if(data) {
        free(data->iso14443_3a_data);
        free(data);
    }
}

void nfc_device_copy_data(const NfcDevice* instance, NfcProtocol protocol, void* data) {
    (void)protocol;
    MfClassicData* dst = data;
    Iso14443_3aData* dst_iso = dst->iso14443_3a_data;
    *dst = instance->data;
    dst->iso14443_3a_data = dst_iso;
    *dst->iso14443_3a_data = *instance->data.iso14443_3a_data;
}

void nfc_device_set_data(NfcDevice* instance, NfcProtocol protocol, const void* data) {
    (void)protocol;
    const MfClassicData* src = data;
    Iso14443_3aData* dst_iso = instance->data.iso14443_3a_data;
    instance->data = *src;
    instance->data.iso14443_3a_data = dst_iso;
    *instance->data.iso14443_3a_data = *src->iso14443_3a_data;
}

const void* nfc_device_get_data(const NfcDevice* instance, NfcProtocol protocol) {
    (void)protocol;
    return &instance->data;
}

const uint8_t* mf_classic_get_uid(const MfClassicData* data, size_t* uid_len) {
    if(uid_len) {
        *uid_len = data->iso14443_3a_data->uid_len;
    }
    return data->iso14443_3a_data->uid;
}

uint8_t mf_classic_get_first_block_num_of_sector(uint8_t sector) {
    return (uint8_t)(sector * 4);
}

uint8_t mf_classic_get_total_sectors_num(MfClassicType type) {
    switch(type) {
    case MfClassicTypeMini:
        return 5;
    case MfClassicType1k:
        return 16;
    case MfClassicType4k:
        return 40;
    default:
        return 16;
    }
}

bool mf_classic_is_card_read(const MfClassicData* data) {
    (void)data;
    return mock.card_read_flag;
}

MfClassicSectorTrailer*
    mf_classic_get_sector_trailer_by_sector(const MfClassicData* data, uint8_t sector) {
    return (MfClassicSectorTrailer*)&data->block[sector * 4 + 3];
}

MfClassicError mf_classic_poller_sync_auth(
    Nfc* nfc,
    uint8_t block_num,
    MfClassicKey* key,
    MfClassicKeyType key_type,
    MfClassicAuthContext* data) {
    (void)nfc;
    (void)data;
    mock.auth_calls++;
    mock.last_auth_block = block_num;
    mock.last_auth_key = *key;
    mock.last_auth_key_type = key_type;
    return mock.auth_return;
}

MfClassicError mf_classic_poller_sync_detect_type(Nfc* nfc, MfClassicType* type) {
    (void)nfc;
    mock.detect_type_calls++;
    *type = mock.detect_type_value;
    return MfClassicErrorNone;
}

MfClassicError
    mf_classic_poller_sync_read(Nfc* nfc, const MfClassicDeviceKeys* keys, MfClassicData* data) {
    (void)nfc;
    (void)data;
    mock.read_calls++;
    mock.last_read_keys = *keys;
    return mock.read_return;
}

/* Unused stubs for bip_parse / disney_infinity_parse / saflok_parse */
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

LocaleDateFormat locale_get_date_format(void) {
    return LocaleDateFormatYMD;
}

LocaleTimeFormat locale_get_time_format(void) {
    return LocaleTimeFormat24h;
}

void locale_format_date(
    FuriString* out,
    const DateTime* dt,
    LocaleDateFormat format,
    const char* separator) {
    (void)out;
    (void)dt;
    (void)format;
    (void)separator;
}

void locale_format_time(FuriString* out, const DateTime* dt, LocaleTimeFormat format, bool seconds) {
    (void)out;
    (void)dt;
    (void)format;
    (void)seconds;
}

/* ---- Tests ---- */

static void test_bip_verify(void) {
    const NfcSupportedCardsPlugin* plugin = bip_plugin_ep()->entry_point;
    Nfc nfc = {};

    /* Valid Bip card: sector-0 auth returns MfClassicErrorNone -> verified == true */
    mock_reset();
    mock.auth_return = MfClassicErrorNone;
    assert(plugin->verify(&nfc) == true);
    assert(mock.auth_calls == 1);
    assert(mock.last_auth_block == 0);

    /* Non-Bip card: sector-0 auth fails -> verified == false */
    mock_reset();
    mock.auth_return = MfClassicErrorAuth;
    assert(plugin->verify(&nfc) == false);
    assert(mock.auth_calls == 1);
}

static void test_disney_infinity_prechecks(void) {
    const NfcSupportedCardsPlugin* plugin = disney_infinity_plugin_ep()->entry_point;
    Nfc nfc = {};
    NfcDevice dev = {};
    Iso14443_3aData iso = {};
    dev.data.iso14443_3a_data = &iso;

    /* Non-7-byte UID (4-byte) must reject immediately without auth or read */
    mock_reset();
    iso.uid_len = 4;
    memcpy(iso.uid, (uint8_t[]){0x01, 0x02, 0x03, 0x04}, 4);
    assert(plugin->read(&nfc, &dev) == false);
    assert(mock.auth_calls == 0);
    assert(mock.detect_type_calls == 0);
    assert(mock.read_calls == 0);

    /* 7-byte UID with failed sector-0 auth must abort before full read */
    mock_reset();
    iso.uid_len = 7;
    memcpy(iso.uid, (uint8_t[]){0x04, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66}, 7);
    mock.auth_return = MfClassicErrorAuth;
    assert(plugin->read(&nfc, &dev) == false);
    assert(mock.auth_calls == 1);
    assert(mock.last_auth_block == 0);
    assert(mock.read_calls == 0);

    /* 7-byte UID with successful sector-0 auth proceeds to full read with derived key */
    mock_reset();
    MfClassicKey expected_key = {};
    di_key(iso.uid, &expected_key);
    assert(plugin->read(&nfc, &dev) == true);
    assert(mock.auth_calls == 1);
    assert(memcmp(mock.last_auth_key.data, expected_key.data, 6) == 0);
    assert(mock.read_calls == 1);
    assert(memcmp(mock.last_read_keys.key_a[0].data, expected_key.data, 6) == 0);
}

static void test_saflok_prechecks_and_immutable_keys(void) {
    const NfcSupportedCardsPlugin* plugin = saflok_plugin_ep()->entry_point;
    Nfc nfc = {};
    NfcDevice dev = {};
    Iso14443_3aData iso = {};
    dev.data.iso14443_3a_data = &iso;

    /* Failed sector-0 auth aborts before full read */
    mock_reset();
    iso.uid_len = 4;
    memcpy(iso.uid, (uint8_t[]){0xAA, 0xBB, 0xCC, 0xDD}, 4);
    mock.auth_return = MfClassicErrorAuth;
    assert(plugin->read(&nfc, &dev) == false);
    assert(mock.auth_calls == 1);
    assert(mock.last_auth_block == 0);
    assert(mock.read_calls == 0);

    /* Read card #1 with UID1 */
    mock_reset();
    uint8_t uid1[4] = {0x12, 0x34, 0x56, 0x78};
    uint8_t key1[6] = {};
    generate_saflok_key(uid1, key1);
    iso.uid_len = 4;
    memcpy(iso.uid, uid1, 4);
    assert(plugin->read(&nfc, &dev) == true);
    assert(mock.auth_calls == 1);
    assert(memcmp(mock.last_auth_key.data, key1, 6) == 0);
    assert(mock.read_calls == 1);
    assert(memcmp(mock.last_read_keys.key_a[0].data, key1, 6) == 0);
    assert(memcmp(mock.last_read_keys.key_a[4].data, key1, 6) == 0);

    /* Read card #2 with UID2: static table must NOT retain key1 */
    mock_reset();
    uint8_t uid2[4] = {0x9A, 0xBC, 0xDE, 0xF0};
    uint8_t key2[6] = {};
    generate_saflok_key(uid2, key2);
    assert(memcmp(key1, key2, 6) != 0);
    iso.uid_len = 4;
    memcpy(iso.uid, uid2, 4);
    assert(plugin->read(&nfc, &dev) == true);
    assert(mock.auth_calls == 1);
    assert(memcmp(mock.last_auth_key.data, key2, 6) == 0);
    assert(mock.read_calls == 1);
    assert(memcmp(mock.last_read_keys.key_a[0].data, key2, 6) == 0);
    assert(memcmp(mock.last_read_keys.key_a[4].data, key2, 6) == 0);
}

int main(void) {
    test_bip_verify();
    test_disney_infinity_prechecks();
    test_saflok_prechecks_and_immutable_keys();
    printf("All NFC supported-card plugin precheck tests passed.\n");
    return 0;
}
