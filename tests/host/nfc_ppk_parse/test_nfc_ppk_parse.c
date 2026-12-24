#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <bit_lib/bit_lib.h>
#include <flipper_application/flipper_application.h>
#include <flipper_format/flipper_format.h>
#include <furi.h>
#include <nfc/nfc.h>
#include <nfc/nfc_device.h>
#include <nfc/protocols/mf_classic/mf_classic.h>
#include <nfc/protocols/mf_classic/mf_classic_poller_sync.h>
#include <storage/storage.h>

#include "applications/main/nfc/api/ppk/ppk_util.h"
#include "applications/main/nfc/plugins/supported_cards/nfc_supported_card_plugin.h"

extern const FlipperAppPluginDescriptor* sev_tk_plugin_ep(void);
extern const FlipperAppPluginDescriptor* szppk_so_plugin_ep(void);
extern const FlipperAppPluginDescriptor* sk_tk_plugin_ep(void);

struct FlipperFormat {
    int dummy;
};

struct Storage {
    int dummy;
};

static struct Storage g_storage;
static bool g_mock_station_lookup = false;
static int g_storage_open_count = 0;

void* furi_record_open(const char* name) {
    assert(strcmp(name, RECORD_STORAGE) == 0);
    g_storage_open_count++;
    return &g_storage;
}

void furi_record_close(const char* name) {
    assert(strcmp(name, RECORD_STORAGE) == 0);
    assert(g_storage_open_count > 0);
    g_storage_open_count--;
}

FlipperFormat* flipper_format_file_alloc(Storage* storage) {
    assert(storage == &g_storage);
    return (FlipperFormat*)calloc(1, sizeof(FlipperFormat));
}

void flipper_format_free(FlipperFormat* flipper_format) {
    free(flipper_format);
}

bool flipper_format_file_open_existing(FlipperFormat* flipper_format, const char* path) {
    assert(flipper_format != NULL);
    assert(path != NULL);
    return g_mock_station_lookup;
}

bool flipper_format_read_string(FlipperFormat* flipper_format, const char* key, FuriString* data) {
    assert(flipper_format != NULL);
    assert(key != NULL);
    assert(data != NULL);
    if(!g_mock_station_lookup) {
        return false;
    }
    furi_string_printf(data, "Central Railway Station Platform %s", key);
    return true;
}

bool flipper_format_rewind(FlipperFormat* flipper_format) {
    assert(flipper_format != NULL);
    return true;
}

const void* nfc_device_get_data(const NfcDevice* instance, NfcProtocol protocol) {
    assert(instance != NULL);
    assert(protocol == NfcProtocolMfClassic);
    return &instance->data;
}

bool nfc_device_copy_data(const NfcDevice* instance, NfcProtocol protocol, void* data) {
    assert(instance != NULL);
    assert(protocol == NfcProtocolMfClassic);
    memcpy(data, &instance->data, sizeof(MfClassicData));
    return true;
}

void nfc_device_set_data(NfcDevice* instance, NfcProtocol protocol, const void* data) {
    assert(instance != NULL);
    assert(protocol == NfcProtocolMfClassic);
    memcpy(&instance->data, data, sizeof(MfClassicData));
}

MfClassicData* mf_classic_alloc(void) {
    return (MfClassicData*)calloc(1, sizeof(MfClassicData));
}

void mf_classic_free(MfClassicData* data) {
    free(data);
}

uint8_t mf_classic_get_total_sectors_num(MfClassicType type) {
    switch(type) {
    case MfClassicTypeMini:
        return 5;
    case MfClassicType1k:
        return 16;
    case MfClassicType4k:
    default:
        return 40;
    }
}

uint8_t mf_classic_get_first_block_num_of_sector(uint8_t sector) {
    if(sector < 32) {
        return (uint8_t)(sector * 4);
    }
    return (uint8_t)(128 + (sector - 32) * 16);
}

MfClassicSectorTrailer*
    mf_classic_get_sector_trailer_by_sector(const MfClassicData* data, uint8_t sector_num) {
    assert(data != NULL);
    assert(sector_num < MF_CLASSIC_TOTAL_SECTORS_MAX);
    uint8_t trailer_block = (sector_num < 32) ? (uint8_t)(sector_num * 4 + 3) :
                                                (uint8_t)(128 + (sector_num - 32) * 16 + 15);
    return (MfClassicSectorTrailer*)&data->block[trailer_block];
}

MfClassicError mf_classic_poller_sync_auth(
    Nfc* nfc,
    uint8_t block_num,
    const MfClassicKey* key,
    MfClassicKeyType key_type,
    MfClassicAuthContext* data) {
    UNUSED(nfc);
    UNUSED(block_num);
    UNUSED(key);
    UNUSED(key_type);
    UNUSED(data);
    return MfClassicErrorNotPresent;
}

MfClassicError mf_classic_poller_sync_detect_type(Nfc* nfc, MfClassicType* type) {
    UNUSED(nfc);
    UNUSED(type);
    return MfClassicErrorNotPresent;
}

MfClassicError
    mf_classic_poller_sync_read(Nfc* nfc, const MfClassicDeviceKeys* keys, MfClassicData* data) {
    UNUSED(nfc);
    UNUSED(keys);
    UNUSED(data);
    return MfClassicErrorNotPresent;
}

static void set_verify_key(NfcDevice* dev, uint64_t key_a) {
    MfClassicSectorTrailer* sec_tr =
        mf_classic_get_sector_trailer_by_sector(&dev->data, PPK_VERIFY_SECTOR);
    bit_lib_num_to_bytes_be(key_a, 6, sec_tr->key_a.data);
}

static bool run_plugin_parse(
    const FlipperAppPluginDescriptor* desc,
    const NfcDevice* dev,
    FuriString* parsed_data) {
    const NfcSupportedCardsPlugin* plugin = (const NfcSupportedCardsPlugin*)desc->entry_point;
    assert(plugin != NULL);
    assert(plugin->parse != NULL);
    return plugin->parse(dev, parsed_data);
}

static void test_wrong_verify_key(void) {
    NfcDevice dev;
    memset(&dev, 0, sizeof(dev));
    set_verify_key(&dev, 0x112233445566ULL);

    FuriString* parsed_data = furi_string_alloc();
    bool ok = run_plugin_parse(sev_tk_plugin_ep(), &dev, parsed_data);
    assert(!ok);
    assert(furi_string_empty(parsed_data));
    assert(g_storage_open_count == 0);
    furi_string_free(parsed_data);
}

static void test_sevppk_single_ticket(void) {
    NfcDevice dev;
    memset(&dev, 0, sizeof(dev));
    set_verify_key(&dev, 0x9AC9A9B5E809ULL);

    dev.data.block[FIRST_PPK_TICKET_OFFSET].data[0] = 0x06;
    dev.data.block[FIRST_PPK_TICKET_OFFSET].data[5] = 0x01;
    dev.data.block[FIRST_PPK_TICKET_OFFSET].data[8] = 0x02;
    dev.data.block[SECOND_PPK_TICKET_OFFSET].data[0] = 0x00;

    FuriString* parsed_data = furi_string_alloc();
    bool ok = run_plugin_parse(sev_tk_plugin_ep(), &dev, parsed_data);
    assert(ok);
    assert(g_storage_open_count == 0);

    const char* out = furi_string_get_cstr(parsed_data);
    assert(strstr(out, "SevPPK Transport Card") != NULL);
    assert(strstr(out, "Type:> 10 rides") != NULL);
    assert(strstr(out, "From:>1f0001") != NULL);
    assert(strstr(out, "To:>1F0002") != NULL);
    assert(strstr(out, "Second Ticket:") == NULL);
    furi_string_free(parsed_data);
}

static void test_sevppk_dual_ticket(void) {
    NfcDevice dev;
    memset(&dev, 0, sizeof(dev));
    set_verify_key(&dev, 0x9AC9A9B5E809ULL);

    dev.data.block[FIRST_PPK_TICKET_OFFSET].data[0] = 0x06;
    dev.data.block[FIRST_PPK_TICKET_OFFSET].data[5] = 0x01;
    dev.data.block[FIRST_PPK_TICKET_OFFSET].data[8] = 0x02;
    dev.data.block[SECOND_PPK_TICKET_OFFSET].data[0] = 0x06;
    dev.data.block[SECOND_PPK_TICKET_OFFSET].data[5] = 0x03;
    dev.data.block[SECOND_PPK_TICKET_OFFSET].data[8] = 0x04;

    FuriString* parsed_data = furi_string_alloc();
    bool ok = run_plugin_parse(sev_tk_plugin_ep(), &dev, parsed_data);
    assert(ok);
    assert(g_storage_open_count == 0);

    const char* out = furi_string_get_cstr(parsed_data);
    assert(strstr(out, "SevPPK Transport Card") != NULL);
    assert(strstr(out, "From:>1f0001") != NULL);
    assert(strstr(out, "To:>1F0002") != NULL);
    assert(strstr(out, "Second Ticket:") != NULL);
    assert(strstr(out, "From:>1f0003") != NULL);
    assert(strstr(out, "To:>1F0004") != NULL);
    furi_string_free(parsed_data);
}

static void test_szppk_dual_ticket_and_accompany(void) {
    NfcDevice dev;
    memset(&dev, 0, sizeof(dev));
    set_verify_key(&dev, 0x2EA9493CAA7CULL);

    /* Dual-ticket transport card */
    dev.data.block[FIRST_PPK_TICKET_OFFSET].data[0] = 0x18;
    dev.data.block[FIRST_PPK_TICKET_OFFSET].data[5] = 0x10;
    dev.data.block[FIRST_PPK_TICKET_OFFSET].data[8] = 0x20;
    dev.data.block[SECOND_PPK_TICKET_OFFSET].data[0] = 0x02;
    dev.data.block[SECOND_PPK_TICKET_OFFSET].data[5] = 0x30;
    dev.data.block[SECOND_PPK_TICKET_OFFSET].data[8] = 0x40;

    FuriString* parsed_data = furi_string_alloc();
    bool ok = run_plugin_parse(szppk_so_plugin_ep(), &dev, parsed_data);
    assert(ok);
    assert(g_storage_open_count == 0);

    const char* out = furi_string_get_cstr(parsed_data);
    assert(strstr(out, "SZPPK Transport Card") != NULL);
    assert(strstr(out, "Type:> 30 days unlim.") != NULL);
    assert(strstr(out, "Second Ticket:\nType:> 5 days unlim.") != NULL);
    assert(strstr(out, "From:>1E0030") != NULL);
    assert(strstr(out, "To:>1E0040") != NULL);
    furi_string_free(parsed_data);

    /* Accompany card (departure_uic == destination_uic) with secondary ticket */
    dev.data.block[FIRST_PPK_TICKET_OFFSET].data[5] = 0x55;
    dev.data.block[FIRST_PPK_TICKET_OFFSET].data[8] = 0x55;

    parsed_data = furi_string_alloc();
    ok = run_plugin_parse(szppk_so_plugin_ep(), &dev, parsed_data);
    assert(ok);
    assert(g_storage_open_count == 0);

    out = furi_string_get_cstr(parsed_data);
    assert(strstr(out, "SZPPK Accompany Card") != NULL);
    assert(strstr(out, "Second Ticket:") != NULL);
    furi_string_free(parsed_data);
}

static void test_skppk_dual_ticket(void) {
    NfcDevice dev;
    memset(&dev, 0, sizeof(dev));
    set_verify_key(&dev, 0xE9E3265B45B1ULL);

    dev.data.block[FIRST_PPK_TICKET_OFFSET].data[0] = 0x1B;
    dev.data.block[FIRST_PPK_TICKET_OFFSET].data[5] = 0x0A;
    dev.data.block[FIRST_PPK_TICKET_OFFSET].data[8] = 0x0B;
    dev.data.block[SECOND_PPK_TICKET_OFFSET].data[0] = 0x06;
    dev.data.block[SECOND_PPK_TICKET_OFFSET].data[5] = 0x0C;
    dev.data.block[SECOND_PPK_TICKET_OFFSET].data[8] = 0x0D;

    FuriString* parsed_data = furi_string_alloc();
    bool ok = run_plugin_parse(sk_tk_plugin_ep(), &dev, parsed_data);
    assert(ok);
    assert(g_storage_open_count == 0);

    const char* out = furi_string_get_cstr(parsed_data);
    assert(strstr(out, "SKPPK Transport Card") != NULL);
    assert(strstr(out, "Type:> 20 rides.") != NULL);
    assert(strstr(out, "Second Ticket:\nType:> 10 rides") != NULL);
    assert(strstr(out, "From:>1f000C") != NULL);
    assert(strstr(out, "To:>1F000D") != NULL);
    furi_string_free(parsed_data);
}

static void test_dual_ticket_resolved_long_station_names(void) {
    g_mock_station_lookup = true;

    NfcDevice dev;
    memset(&dev, 0, sizeof(dev));
    set_verify_key(&dev, 0x9AC9A9B5E809ULL);

    dev.data.block[FIRST_PPK_TICKET_OFFSET].data[0] = 0x06;
    dev.data.block[FIRST_PPK_TICKET_OFFSET].data[5] = 0x01;
    dev.data.block[FIRST_PPK_TICKET_OFFSET].data[8] = 0x02;
    dev.data.block[FIRST_TICKET_VALUE_BLOCK + 1].data[8] = 0x80;
    dev.data.block[SECOND_PPK_TICKET_OFFSET].data[0] = 0x06;
    dev.data.block[SECOND_PPK_TICKET_OFFSET].data[5] = 0x03;
    dev.data.block[SECOND_PPK_TICKET_OFFSET].data[8] = 0x04;
    dev.data.block[SECOND_TICKET_VALUE_BLOCK + 1].data[8] = 0x1F;

    FuriString* parsed_data = furi_string_alloc();
    bool ok = run_plugin_parse(sev_tk_plugin_ep(), &dev, parsed_data);
    g_mock_station_lookup = false;

    assert(ok);
    assert(g_storage_open_count == 0);

    const char* out = furi_string_get_cstr(parsed_data);
    assert(strstr(out, "Central Railway Station Platform 0001") != NULL);
    assert(strstr(out, "Central Railway Station Platform 0002") != NULL);
    assert(strstr(out, "Central Railway Station Platform 0003") != NULL);
    assert(strstr(out, "Central Railway Station Platform 0004") != NULL);
    furi_string_free(parsed_data);
}

int main(void) {
    test_wrong_verify_key();
    test_sevppk_single_ticket();
    test_sevppk_dual_ticket();
    test_szppk_dual_ticket_and_accompany();
    test_skppk_dual_ticket();
    test_dual_ticket_resolved_long_station_names();
    puts("nfc_ppk_parse: all tests passed");
    return 0;
}
