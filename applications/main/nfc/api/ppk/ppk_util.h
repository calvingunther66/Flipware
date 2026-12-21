#pragma once

#include <datetime.h>
#include <furi/core/string.h>
#include <nfc/nfc.h>
#include <nfc/nfc_device.h>
#include <nfc/protocols/mf_classic/mf_classic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PPK_WHOLE_EPOCH_START     946684800 // 2000-01-01
#define PPK_CURRENT_EPOCH_START   1388534400 // 2014-01-01
#define SECONDS_IN_A_DAY          86400
#define SECONDS_IN_A_MINUTE       60
#define FIRST_PPK_TICKET_OFFSET   76
#define FIRST_TICKET_VALUE_BLOCK  77
#define SECOND_PPK_TICKET_OFFSET  88
#define SECOND_TICKET_VALUE_BLOCK 89
#define PPK_VERIFY_SECTOR         19

typedef struct {
    uint64_t a;
    uint64_t b;
} MfClassicKeyPair;

typedef struct {
    uint16_t departure_uic;
    uint16_t destination_uic;
    uint16_t trip_start_uic;
    uint16_t trip_end_uic;
    FuriString* departure_name;
    FuriString* destination_name;
    FuriString* trip_start_sta_name;
    FuriString* trip_end_sta_name;
    uint8_t value_data;
    uint8_t current_status;
    uint16_t valid_from_data;
    uint16_t valid_till_data;
    DateTime valid_from;
    DateTime valid_till;
    uint32_t tap_data;
    DateTime tap_time;
    uint8_t first_ticket_marker;
    uint8_t second_ticket_marker;
    uint8_t ppk_cnt;
} TicketData;

typedef void (*PpkAccompanyFormatFn)(const TicketData* ticket, FuriString* parsed_data);

typedef struct {
    const MfClassicKeyPair* keys;
    size_t keys_count;
    MfClassicType initial_type;
    bool use_card_sector_count;
    const char* asset_path;
    const char* departure_fallback_prefix;
    const char* station_fallback_prefix;
    const char* card_name;
    uint8_t exit_status_byte;
    bool second_ticket_header_newline;
    bool twenty_rides_trailing_dot;
    bool unknown_first_marker_newline;
    bool valid_thru_trailing_newline;
    bool not_used_prints_ppk_cnt;
    bool pass_status_leading_newline;
    PpkAccompanyFormatFn format_accompany_card;
} PpkCardConfig;

bool ppk_verify(Nfc* nfc, const PpkCardConfig* config);
bool ppk_read(Nfc* nfc, NfcDevice* device, const PpkCardConfig* config);
bool ppk_parse(const NfcDevice* device, FuriString* parsed_data, const PpkCardConfig* config);

#ifdef __cplusplus
}
#endif
