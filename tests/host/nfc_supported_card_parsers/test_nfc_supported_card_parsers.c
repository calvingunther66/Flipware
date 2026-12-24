#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <furi.h>
#include <flipper_application.h>
#include <applications/services/locale/locale.h>
#include <lib/nfc/protocols/mf_desfire/mf_desfire.h>
#include <nfc/protocols/mf_classic/mf_classic_poller_sync.h>
#include <nfc/protocols/slix/slix.h>
#include <applications/main/nfc/plugins/supported_cards/nfc_supported_card_plugin.h>

extern const FlipperAppPluginDescriptor* opal_plugin_ep(void);
extern const FlipperAppPluginDescriptor* myki_plugin_ep(void);
extern const FlipperAppPluginDescriptor* itso_plugin_ep(void);
extern const FlipperAppPluginDescriptor* smartrider_plugin_ep(void);
extern const FlipperAppPluginDescriptor* ndef_plugin_ep(void);

struct NfcDevice {
    NfcProtocol protocol;
    const void* data;
    const char* name;
};

/* ---------- Shared NFC & Locale Stubs ---------- */

const void* nfc_device_get_data(const NfcDevice* instance, NfcProtocol protocol) {
    assert(instance != NULL);
    assert(instance->protocol == protocol);
    return instance->data;
}

const char* nfc_device_get_name(const NfcDevice* instance, NfcDeviceNameType name_type) {
    (void)name_type;
    return (instance && instance->name) ? instance->name : "SLIX";
}

void nfc_device_copy_data(const NfcDevice* instance, NfcProtocol protocol, void* data) {
    (void)instance;
    (void)protocol;
    (void)data;
}

void nfc_device_set_data(NfcDevice* instance, NfcProtocol protocol, const void* data) {
    (void)instance;
    (void)protocol;
    (void)data;
}

LocaleDateFormat locale_get_date_format(void) {
    return LocaleDateFormatYMD;
}

LocaleTimeFormat locale_get_time_format(void) {
    return LocaleTimeFormat24h;
}

void locale_format_date(
    FuriString* out_str,
    const DateTime* datetime,
    const LocaleDateFormat format,
    const char* separator) {
    (void)format;
    furi_string_printf(
        out_str,
        "%04u%s%02u%s%02u",
        datetime->year,
        separator,
        datetime->month,
        separator,
        datetime->day);
}

void locale_format_time(
    FuriString* out_str,
    const DateTime* datetime,
    const LocaleTimeFormat format,
    const bool show_seconds) {
    (void)format;
    if(show_seconds) {
        furi_string_printf(
            out_str, "%02u:%02u:%02u", datetime->hour, datetime->minute, datetime->second);
    } else {
        furi_string_printf(out_str, "%02u:%02u", datetime->hour, datetime->minute);
    }
}

/* ---------- DESFire Stubs ---------- */

const MfDesfireApplication*
    mf_desfire_get_application(const MfDesfireData* data, const MfDesfireApplicationId* app_id) {
    if(!data || !data->has_app || !app_id) return NULL;
    if(memcmp(data->app.app_id.data, app_id->data, MF_DESFIRE_APP_ID_SIZE) != 0) return NULL;
    return &data->app;
}

const MfDesfireFileSettings*
    mf_desfire_get_file_settings(const MfDesfireApplication* data, const MfDesfireFileId* file_id) {
    if(!data || !data->has_file_settings || !file_id) return NULL;
    if(data->file_id != *file_id) return NULL;
    return &data->file_settings;
}

const MfDesfireFileData*
    mf_desfire_get_file_data(const MfDesfireApplication* data, const MfDesfireFileId* file_id) {
    if(!data || !data->has_file_data || !file_id) return NULL;
    if(data->file_id != *file_id) return NULL;
    return &data->file_data;
}

/* ---------- MIFARE Classic Stubs ---------- */

MfClassicData* mf_classic_alloc(void) {
    return (MfClassicData*)calloc(1, sizeof(MfClassicData));
}

void mf_classic_free(MfClassicData* data) {
    free(data);
}

uint8_t mf_classic_get_first_block_num_of_sector(uint8_t sector) {
    return (uint8_t)(sector * 4U);
}

size_t mf_classic_get_total_sectors_num(MfClassicType type) {
    return (type == MfClassicType1k) ? MF_CLASSIC_1K_SECTORS : 0;
}

bool mf_classic_is_block_read(const MfClassicData* data, uint8_t block_num) {
    if(!data || block_num >= MF_CLASSIC_1K_BLOCKS) return false;
    return (data->block_read_mask & (1ULL << block_num)) != 0;
}

const MfClassicSectorTrailer*
    mf_classic_get_sector_trailer_by_sector(const MfClassicData* data, uint8_t sector) {
    if(!data || sector >= MF_CLASSIC_1K_SECTORS) return NULL;
    return (const MfClassicSectorTrailer*)&data->block[sector * 4U + 3U];
}

MfClassicError mf_classic_poller_sync_auth(
    Nfc* nfc,
    uint8_t block_num,
    const MfClassicKey* key,
    MfClassicKeyType key_type,
    void* context) {
    (void)nfc;
    (void)block_num;
    (void)key;
    (void)key_type;
    (void)context;
    return MfClassicErrorNotPresent;
}

MfClassicError mf_classic_poller_sync_read_block(
    Nfc* nfc,
    uint8_t block_num,
    const MfClassicKey* key,
    MfClassicKeyType key_type,
    MfClassicBlock* data) {
    (void)nfc;
    (void)block_num;
    (void)key;
    (void)key_type;
    (void)data;
    return MfClassicErrorNotPresent;
}

MfClassicError mf_classic_poller_sync_detect_type(Nfc* nfc, MfClassicType* type) {
    (void)nfc;
    (void)type;
    return MfClassicErrorNotPresent;
}

MfClassicError
    mf_classic_poller_sync_read(Nfc* nfc, const MfClassicDeviceKeys* keys, MfClassicData* data) {
    (void)nfc;
    (void)keys;
    (void)data;
    return MfClassicErrorNotPresent;
}

/* ---------- ISO15693-3 / SLIX Stubs ---------- */

uint8_t iso15693_3_get_block_size(const Iso15693_3Data* data) {
    return data->block_size;
}

uint16_t iso15693_3_get_block_count(const Iso15693_3Data* data) {
    return data->block_count;
}

/* ---------- Helpers ---------- */

static bool run_plugin_parse(
    const FlipperAppPluginDescriptor* (*ep)(void),
    const NfcDevice* dev,
    FuriString* out) {
    const FlipperAppPluginDescriptor* desc = ep();
    assert(desc != NULL);
    const NfcSupportedCardsPlugin* plugin = (const NfcSupportedCardsPlugin*)desc->entry_point;
    assert(plugin != NULL && plugin->parse != NULL);
    furi_string_reset(out);
    return plugin->parse(dev, out);
}

static SimpleArray* make_byte_array(const uint8_t* bytes, size_t len) {
    SimpleArray* arr = simple_array_alloc(&simple_array_config_uint8_t);
    if(len > 0) {
        simple_array_init(arr, (uint32_t)len);
        memcpy(simple_array_get_data(arr), bytes, len);
    }
    return arr;
}

/* ---------- Opal Parser Tests ---------- */

typedef struct FURI_PACKED {
    uint32_t serial         : 32;
    uint8_t check_digit     : 4;
    bool blocked            : 1;
    uint16_t txn_number     : 16;
    int32_t balance         : 21;
    uint16_t days           : 15;
    uint16_t minutes        : 11;
    uint8_t mode            : 3;
    uint16_t usage          : 4;
    bool auto_topup         : 1;
    uint8_t weekly_journeys : 4;
    uint16_t checksum       : 16;
} TestOpalFile;

static_assert(sizeof(TestOpalFile) == 16, "TestOpalFile size");

static void test_opal_parser(void) {
    FuriString* out = furi_string_alloc();
    MfDesfireData desfire = {0};
    desfire.has_app = true;
    desfire.app.app_id = (MfDesfireApplicationId){.data = {0x31, 0x45, 0x53}};
    desfire.app.file_id = 0x07;
    desfire.app.has_file_settings = true;
    desfire.app.file_settings.type = MfDesfireFileTypeStandard;
    desfire.app.file_settings.data.size = sizeof(TestOpalFile);
    desfire.app.has_file_data = true;

    NfcDevice dev = {
        .protocol = NfcProtocolMfDesfire,
        .data = &desfire,
    };

    // NULL SimpleArray pointer
    desfire.app.file_data.data = NULL;
    assert(!run_plugin_parse(opal_plugin_ep, &dev, out));

    // Empty (unread) file buffer (0 bytes)
    desfire.app.file_data.data = make_byte_array(NULL, 0);
    assert(!run_plugin_parse(opal_plugin_ep, &dev, out));
    simple_array_free(desfire.app.file_data.data);

    // Truncated file buffer (15 bytes < 16)
    uint8_t short_buf[15] = {0};
    desfire.app.file_data.data = make_byte_array(short_buf, sizeof(short_buf));
    assert(!run_plugin_parse(opal_plugin_ep, &dev, out));
    simple_array_free(desfire.app.file_data.data);

    // Valid 16-byte Opal file
    TestOpalFile valid = {
        .serial = 12345678,
        .check_digit = 9,
        .blocked = false,
        .txn_number = 42,
        .balance = 1525,
        .days = 16000,
        .minutes = 630,
        .mode = 0,
        .usage = 1,
        .auto_topup = false,
        .weekly_journeys = 3,
        .checksum = 0,
    };
    desfire.app.file_data.data = make_byte_array((const uint8_t*)&valid, sizeof(valid));
    assert(run_plugin_parse(opal_plugin_ep, &dev, out));
    const char* s = furi_string_get_cstr(out);
    assert(strstr(s, "Opal: $15.25") != NULL);
    assert(strstr(s, "3085 2201 2345 6789") != NULL);
    assert(strstr(s, "Rail / Metro, Tap on: new journey") != NULL);
    simple_array_free(desfire.app.file_data.data);

    furi_string_free(out);
}

/* ---------- Myki Parser Tests ---------- */

typedef struct {
    uint32_t top;
    uint32_t bottom;
} TestMykiFile;

static void test_myki_parser(void) {
    FuriString* out = furi_string_alloc();
    MfDesfireData desfire = {0};
    desfire.has_app = true;
    desfire.app.app_id = (MfDesfireApplicationId){.data = {0x00, 0x11, 0xf2}};
    desfire.app.file_id = 0x0f;
    desfire.app.has_file_settings = true;
    desfire.app.file_settings.type = MfDesfireFileTypeStandard;
    desfire.app.file_settings.data.size = sizeof(TestMykiFile);
    desfire.app.has_file_data = true;

    NfcDevice dev = {
        .protocol = NfcProtocolMfDesfire,
        .data = &desfire,
    };

    // NULL SimpleArray pointer
    desfire.app.file_data.data = NULL;
    assert(!run_plugin_parse(myki_plugin_ep, &dev, out));

    // Empty (unread) file buffer (0 bytes)
    desfire.app.file_data.data = make_byte_array(NULL, 0);
    assert(!run_plugin_parse(myki_plugin_ep, &dev, out));
    simple_array_free(desfire.app.file_data.data);

    // Truncated file buffer (7 bytes < 8)
    uint8_t short_buf[7] = {0};
    desfire.app.file_data.data = make_byte_array(short_buf, sizeof(short_buf));
    assert(!run_plugin_parse(myki_plugin_ep, &dev, out));
    simple_array_free(desfire.app.file_data.data);

    // Valid 8-byte Myki file
    TestMykiFile valid = {
        .top = 308425UL,
        .bottom = 12345678UL,
    };
    desfire.app.file_data.data = make_byte_array((const uint8_t*)&valid, sizeof(valid));
    assert(run_plugin_parse(myki_plugin_ep, &dev, out));
    assert(strstr(furi_string_get_cstr(out), "myki\nNo.: 3 08425 1234 5678") != NULL);
    simple_array_free(desfire.app.file_data.data);

    furi_string_free(out);
}

/* ---------- ITSO Parser Tests ---------- */

static void test_itso_parser(void) {
    FuriString* out = furi_string_alloc();
    MfDesfireData desfire = {0};
    desfire.has_app = true;
    desfire.app.app_id = (MfDesfireApplicationId){.data = {0x16, 0x02, 0xa0}};
    desfire.app.file_id = 0x0f;
    desfire.app.has_file_settings = true;
    desfire.app.file_settings.type = MfDesfireFileTypeStandard;
    desfire.app.file_settings.data.size = 32;
    desfire.app.has_file_data = true;

    NfcDevice dev = {
        .protocol = NfcProtocolMfDesfire,
        .data = &desfire,
    };

    // NULL SimpleArray pointer
    desfire.app.file_data.data = NULL;
    assert(!run_plugin_parse(itso_plugin_ep, &dev, out));

    // Empty (unread) file buffer (0 bytes)
    desfire.app.file_data.data = make_byte_array(NULL, 0);
    assert(!run_plugin_parse(itso_plugin_ep, &dev, out));
    simple_array_free(desfire.app.file_data.data);

    // Truncated file buffer (31 bytes < 32)
    uint8_t short_buf[31] = {0};
    desfire.app.file_data.data = make_byte_array(short_buf, sizeof(short_buf));
    assert(!run_plugin_parse(itso_plugin_ep, &dev, out));
    simple_array_free(desfire.app.file_data.data);

    // Valid 32-byte ITSO file: big-endian 1000633597123456 7890123456782710 ...
    const uint8_t valid[32] = {
        0x10, 0x00, 0x63, 0x35, 0x97, 0x12, 0x34, 0x56, 0x78, 0x90, 0x12,
        0x34, 0x56, 0x78, 0x27, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    };
    desfire.app.file_data.data = make_byte_array(valid, sizeof(valid));
    assert(run_plugin_parse(itso_plugin_ep, &dev, out));
    const char* s = furi_string_get_cstr(out);
    assert(strstr(s, "ITSO Card\n633597 1234 5678 9012") != NULL);
    assert(strstr(s, "Expiry: ") != NULL);
    simple_array_free(desfire.app.file_data.data);

    furi_string_free(out);
}

/* ---------- SmartRider Parser Tests ---------- */

static void init_smartrider_card(MfClassicData* mfc, uint8_t concession_token) {
    memset(mfc, 0, sizeof(*mfc));
    mfc->type = MfClassicType1k;

    // Sector 0 Key A: STANDARD_KEYS[0]
    static const uint8_t key0[6] = {0x20, 0x31, 0xD1, 0xE5, 0x7A, 0x3B};
    memcpy(mfc->block[3].data, key0, sizeof(key0));

    // Mark required blocks as read: {14, 4, 5, 1, 52, 50, 0}
    static const uint8_t req[] = {14, 4, 5, 1, 52, 50, 0};
    for(size_t i = 0; i < sizeof(req); i++) {
        mfc->block_read_mask |= (1ULL << req[i]);
    }

    // Balance = 1234 ($12.34) at block 14 offset 7 (LE)
    mfc->block[14].data[7] = 0xD2;
    mfc->block[14].data[8] = 0x04;

    // Concession token at block 5 offset 8
    mfc->block[5].data[8] = concession_token;
}

static void test_smartrider_parser(void) {
    FuriString* out = furi_string_alloc();
    MfClassicData mfc;
    NfcDevice dev = {
        .protocol = NfcProtocolMfClassic,
        .data = &mfc,
    };

    // Unnamed NULL-entry tokens and out-of-range tokens must all produce "Unknown"
    static const uint8_t unknown_tokens[] = {3, 5, 8, 9, 10, 11, 12, 13, 0x11, 0x7F, 0xFF};
    for(size_t i = 0; i < sizeof(unknown_tokens); i++) {
        init_smartrider_card(&mfc, unknown_tokens[i]);
        assert(run_plugin_parse(smartrider_plugin_ep, &dev, out));
        const char* s = furi_string_get_cstr(out);
        assert(strstr(s, "Concession: Unknown\n") != NULL);
        assert(strstr(s, "Balance: $12.34\n") != NULL);
    }

    // Valid named tokens must preserve their exact labels
    struct {
        uint8_t token;
        const char* expected;
    } named_cases[] = {
        {0x00, "Concession: Pre-issue\n"},
        {0x01, "Concession: Standard Fare\n"},
        {0x02, "Concession: Student\n"},
        {0x04, "Concession: Tertiary\n"},
        {0x06, "Concession: Seniors\n"},
        {0x07, "Concession: Health Care\n"},
        {0x0E, "Concession: PTA Staff\n"},
        {0x0F, "Concession: Pensioner\n"},
        {0x10, "Concession: Free Travel\n"},
    };
    for(size_t i = 0; i < COUNT_OF(named_cases); i++) {
        init_smartrider_card(&mfc, named_cases[i].token);
        assert(run_plugin_parse(smartrider_plugin_ep, &dev, out));
        assert(strstr(furi_string_get_cstr(out), named_cases[i].expected) != NULL);
    }

    furi_string_free(out);
}

/* ---------- SLIX NDEF Parser Tests ---------- */

static void test_ndef_slix_parser(void) {
    FuriString* out = furi_string_alloc();
    Iso15693_3Data iso = {0};
    NfcDevice dev = {
        .protocol = NfcProtocolIso15693_3,
        .data = &iso,
        .name = "SLIX",
    };

    // NULL block_data pointer
    iso.block_size = SLIX_BLOCK_SIZE;
    iso.block_count = 28;
    iso.block_data = NULL;
    assert(!run_plugin_parse(ndef_plugin_ep, &dev, out));

    // Empty block_data (0 bytes)
    iso.block_data = make_byte_array(NULL, 0);
    assert(!run_plugin_parse(ndef_plugin_ep, &dev, out));
    simple_array_free(iso.block_data);

    // Partial block (< SLIX_BLOCK_SIZE)
    const uint8_t partial[2] = {0xE1, 0x40};
    iso.block_data = make_byte_array(partial, sizeof(partial));
    assert(!run_plugin_parse(ndef_plugin_ep, &dev, out));
    simple_array_free(iso.block_data);

    // Single block only (CC with no data blocks after block 0)
    const uint8_t single_block[4] = {0xE1, 0x40, 0x0E, 0x00};
    iso.block_count = 1;
    iso.block_data = make_byte_array(single_block, sizeof(single_block));
    assert(!run_plugin_parse(ndef_plugin_ep, &dev, out));
    simple_array_free(iso.block_data);

    // Single block in block_data even when block_count claims more blocks
    iso.block_count = 28;
    iso.block_data = make_byte_array(single_block, sizeof(single_block));
    assert(!run_plugin_parse(ndef_plugin_ep, &dev, out));
    simple_array_free(iso.block_data);

    // Capability Container with data_area_size == 0 (0 * 8 <= block_size)
    const uint8_t zero_area[16] = {
        0xE1,
        0x40,
        0x00,
        0x00,
        0x03,
        0x00,
        0xFE,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
    };
    iso.block_count = 4;
    iso.block_data = make_byte_array(zero_area, sizeof(zero_area));
    assert(!run_plugin_parse(ndef_plugin_ep, &dev, out));
    simple_array_free(iso.block_data);

    // Truncated block_data where block_count and cc->data_area_size exceed actual bytes
    const uint8_t truncated[8] = {
        0xE1,
        0x40,
        0x0E,
        0x00, // claims 112 bytes
        0x03,
        0x20,
        0xD1,
        0x01, // claims 32-byte NDEF TLV, truncated at 4 bytes
    };
    iso.block_count = 28;
    iso.block_data = make_byte_array(truncated, sizeof(truncated));
    assert(!run_plugin_parse(ndef_plugin_ep, &dev, out));
    simple_array_free(iso.block_data);

    // Valid SLIX NDEF tag with URI record "https://flip.io"
    const uint8_t valid_slix[24] = {
        // Block 0: Capability Container (magic 0xE1, ver 4, 24 bytes -> 3 * 8)
        0xE1,
        0x40,
        0x03,
        0x00,
        // Block 1..5: NDEF TLV (type 0x03, len 12) + Short URI record + Terminator 0xFE
        0x03,
        0x0C,
        0xD1,
        0x01,
        0x08,
        'U',
        0x04,
        'f',
        'l',
        'i',
        'p',
        '.',
        'i',
        'o',
        0xFE,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
    };
    iso.block_count = 6;
    iso.block_data = make_byte_array(valid_slix, sizeof(valid_slix));
    assert(run_plugin_parse(ndef_plugin_ep, &dev, out));
    assert(strstr(furi_string_get_cstr(out), "URL\nhttps://flip.io") != NULL);
    simple_array_free(iso.block_data);

    furi_string_free(out);
}

int main(void) {
    test_opal_parser();
    test_myki_parser();
    test_itso_parser();
    test_smartrider_parser();
    test_ndef_slix_parser();
    printf("nfc_supported_card_parsers: all tests passed\n");
    return 0;
}
