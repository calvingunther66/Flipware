// Based on parsers written by Leptoptilos and Assasinfil. Also, thanks to WillyJL (<me@willyjl.dev>) for help!

#include "ppk_util.h"

#include <bit_lib/bit_lib.h>
#include <flipper_format/flipper_format.h>
#include <furi.h>
#include <nfc/protocols/mf_classic/mf_classic_poller_sync.h>
#include <storage/storage.h>

static void ppk_uic_to_sta(Storage* storage, const char* file_name, TicketData* ticket) {
    FlipperFormat* file = flipper_format_file_alloc(storage);
    FuriString* departure_uic = furi_string_alloc_printf("%04X", ticket->departure_uic);
    FuriString* destination_uic = furi_string_alloc_printf("%04X", ticket->destination_uic);
    FuriString* trip_start_uic = furi_string_alloc_printf("%04X", ticket->trip_start_uic);
    FuriString* trip_end_uic = furi_string_alloc_printf("%04X", ticket->trip_end_uic);

    if(flipper_format_file_open_existing(file, file_name)) {
        flipper_format_read_string(
            file, furi_string_get_cstr(departure_uic), ticket->departure_name);
        flipper_format_rewind(file);
        flipper_format_read_string(
            file, furi_string_get_cstr(destination_uic), ticket->destination_name);
        flipper_format_rewind(file);
        flipper_format_read_string(
            file, furi_string_get_cstr(trip_start_uic), ticket->trip_start_sta_name);
        flipper_format_rewind(file);
        flipper_format_read_string(
            file, furi_string_get_cstr(trip_end_uic), ticket->trip_end_sta_name);
    }

    flipper_format_free(file);
    furi_string_free(departure_uic);
    furi_string_free(destination_uic);
    furi_string_free(trip_start_uic);
    furi_string_free(trip_end_uic);
}

static void
    ppk_resolve_station_name(Storage* storage, const PpkCardConfig* config, TicketData* ticket) {
    ppk_uic_to_sta(storage, config->asset_path, ticket);
    if(furi_string_utf8_length(ticket->departure_name) <= 2) {
        furi_string_printf(
            ticket->departure_name,
            "%s%04X",
            config->departure_fallback_prefix,
            ticket->departure_uic);
    }
    if(furi_string_utf8_length(ticket->destination_name) <= 2) {
        furi_string_printf(
            ticket->destination_name,
            "%s%04X",
            config->station_fallback_prefix,
            ticket->destination_uic);
    }
    if(furi_string_utf8_length(ticket->trip_start_sta_name) <= 2) {
        furi_string_printf(
            ticket->trip_start_sta_name,
            "%s%04X",
            config->station_fallback_prefix,
            ticket->trip_start_uic);
    }
    if(furi_string_utf8_length(ticket->trip_end_sta_name) <= 2) {
        furi_string_printf(
            ticket->trip_end_sta_name,
            "%s%04X",
            config->station_fallback_prefix,
            ticket->trip_end_uic);
    }
}

static void ppk_extract_data(
    Storage* storage,
    const MfClassicData* data,
    const PpkCardConfig* config,
    TicketData* ticket,
    bool ticket_number) {
    const uint8_t ticket_offset = ticket_number ? SECOND_PPK_TICKET_OFFSET :
                                                  FIRST_PPK_TICKET_OFFSET;
    const uint8_t value_block = ticket_number ? SECOND_TICKET_VALUE_BLOCK :
                                                FIRST_TICKET_VALUE_BLOCK;

    ticket->departure_uic = (data->block[ticket_offset].data[6] << 8) |
                            (data->block[ticket_offset].data[5]);
    ticket->destination_uic = (data->block[ticket_offset].data[9] << 8) |
                              (data->block[ticket_offset].data[8]);
    ticket->value_data = data->block[value_block].data[0];
    ticket->current_status = data->block[value_block + 1].data[8];
    ticket->valid_from_data = (data->block[ticket_offset].data[2] << 8) |
                              (data->block[ticket_offset].data[1]);
    ticket->valid_till_data = (data->block[ticket_offset].data[4] << 8) |
                              (data->block[ticket_offset].data[3]);
    ticket->tap_data = (data->block[value_block + 1].data[2] << 16) |
                       (data->block[value_block + 1].data[1] << 8) |
                       data->block[value_block + 1].data[0];
    ticket->ppk_cnt = data->block[value_block + 1].data[10];
    ticket->trip_start_uic = (data->block[value_block + 1].data[4] << 8) |
                             (data->block[value_block + 1].data[3]);
    ticket->trip_end_uic = (data->block[value_block + 1].data[7] << 8) |
                           (data->block[value_block + 1].data[6]);

    ticket->first_ticket_marker = data->block[FIRST_PPK_TICKET_OFFSET].data[0];
    ticket->second_ticket_marker = data->block[SECOND_PPK_TICKET_OFFSET].data[0];

    const uint32_t valid_from_timestamp =
        PPK_WHOLE_EPOCH_START + ticket->valid_from_data * SECONDS_IN_A_DAY;
    const uint32_t valid_till_timestamp =
        PPK_WHOLE_EPOCH_START + ticket->valid_till_data * SECONDS_IN_A_DAY;
    const uint32_t tap_timestamp =
        PPK_CURRENT_EPOCH_START + ticket->tap_data * SECONDS_IN_A_MINUTE;
    datetime_timestamp_to_datetime(valid_from_timestamp, &ticket->valid_from);
    datetime_timestamp_to_datetime(valid_till_timestamp, &ticket->valid_till);
    datetime_timestamp_to_datetime(tap_timestamp, &ticket->tap_time);
    ppk_resolve_station_name(storage, config, ticket);
}

static void ppk_format_ticket_marker(
    const PpkCardConfig* config,
    FuriString* parsed_data,
    uint8_t marker,
    bool ticket_number) {
    switch(marker) {
    case 0x02:
        furi_string_cat_printf(parsed_data, "Type:> 5 days unlim.");
        break;
    case 0x06:
        furi_string_cat_printf(parsed_data, "Type:> 10 rides");
        break;
    case 0x18:
        furi_string_cat_printf(parsed_data, "Type:> 30 days unlim.");
        break;
    case 0x1B:
        furi_string_cat_printf(
            parsed_data,
            config->twenty_rides_trailing_dot ? "Type:> 20 rides." : "Type:> 20 rides");
        break;
    default:
        furi_string_cat_printf(
            parsed_data,
            (!ticket_number && config->unknown_first_marker_newline) ? "Type: Unknown, 0x%02X\n" :
                                                                       "Type: Unknown, 0x%02X",
            marker);
        break;
    }
}

static void ppk_printf_transport_card(
    const PpkCardConfig* config,
    FuriString* parsed_data,
    const TicketData* ticket,
    bool ticket_number) {
    if(ticket->departure_uic == 0x0000) {
        furi_string_cat_printf(
            parsed_data,
            "\e#Unknown %s Card\n   NO TICKET DATA FOUND \n\nTHE TICKET IS NOT ISSUED\nOR LAYOUT IS UNKNOWN\n",
            config->card_name);
        return;
    }

    if(!ticket_number) {
        furi_string_cat_printf(parsed_data, "\e#%s Transport Card\n", config->card_name);
    } else {
        furi_string_cat_printf(
            parsed_data,
            config->second_ticket_header_newline ? "\e#Second Ticket:\n" : "\e#Second Ticket:");
    }

    const uint8_t marker = ticket_number ? ticket->second_ticket_marker :
                                           ticket->first_ticket_marker;
    ppk_format_ticket_marker(config, parsed_data, marker, ticket_number);

    furi_string_cat_printf(
        parsed_data,
        "\nFrom:>%s\nTo:>%s\nValid From: %02d-%02d-%04d\nValid thru:  %02d-%02d-%04d%s",
        furi_string_get_cstr(ticket->departure_name),
        furi_string_get_cstr(ticket->destination_name),
        ticket->valid_from.day,
        ticket->valid_from.month,
        ticket->valid_from.year,
        ticket->valid_till.day,
        ticket->valid_till.month,
        ticket->valid_till.year,
        config->valid_thru_trailing_newline ? "\n" : "");

    if(ticket->value_data > 0) {
        furi_string_cat_printf(parsed_data, "Rides remain: %02d\n", ticket->value_data);
    }

    const char* pass_prefix = config->pass_status_leading_newline ? "\n" : "";

    if(ticket->current_status == 0x00) {
        if(config->not_used_prints_ppk_cnt) {
            furi_string_cat_printf(
                parsed_data, "Status:> NOT USED\nPPK CNT: %03d\n", ticket->ppk_cnt);
        } else {
            furi_string_cat_printf(parsed_data, "Status:> NOT USED\n");
        }
    } else if(ticket->current_status == 0x80) {
        furi_string_cat_printf(
            parsed_data,
            "%sStatus:> ENTERED STATION\nSta name:> %s\nLast pass on:> %02d-%02d-%04d\nPass time:> %02d:%02d\nPPK CNT: %03d\n",
            pass_prefix,
            furi_string_get_cstr(ticket->trip_start_sta_name),
            ticket->tap_time.day,
            ticket->tap_time.month,
            ticket->tap_time.year,
            ticket->tap_time.hour,
            ticket->tap_time.minute,
            ticket->ppk_cnt);
    } else if(ticket->current_status == config->exit_status_byte) {
        furi_string_cat_printf(
            parsed_data,
            "%sStatus:> EXITED STATION\nSta name:> %s\nLast pass on:> %02d-%02d-%04d\nPass time:> %02d:%02d\nPPK CNT: %03d\n",
            pass_prefix,
            furi_string_get_cstr(ticket->trip_end_sta_name),
            ticket->tap_time.day,
            ticket->tap_time.month,
            ticket->tap_time.year,
            ticket->tap_time.hour,
            ticket->tap_time.minute,
            ticket->ppk_cnt);
    } else {
        furi_string_cat_printf(
            parsed_data,
            "Status:> UNKNOWN (%02X)\nPPK CNT: %03d",
            ticket->current_status,
            ticket->ppk_cnt);
    }
}

bool ppk_verify(Nfc* nfc, const PpkCardConfig* config) {
    furi_assert(nfc);
    furi_assert(config);
    furi_assert(config->keys_count > PPK_VERIFY_SECTOR);

    const uint8_t block_num = mf_classic_get_first_block_num_of_sector(PPK_VERIFY_SECTOR);

    MfClassicKey key = {};
    bit_lib_num_to_bytes_be(config->keys[PPK_VERIFY_SECTOR].a, COUNT_OF(key.data), key.data);

    MfClassicAuthContext auth_ctx = {};
    MfClassicError error =
        mf_classic_poller_sync_auth(nfc, block_num, &key, MfClassicKeyTypeA, &auth_ctx);

    return error == MfClassicErrorNone;
}

bool ppk_read(Nfc* nfc, NfcDevice* device, const PpkCardConfig* config) {
    furi_assert(nfc);
    furi_assert(device);
    furi_assert(config);

    MfClassicData* data = mf_classic_alloc();
    nfc_device_copy_data(device, NfcProtocolMfClassic, data);

    bool is_read = false;
    MfClassicType type = config->initial_type;
    MfClassicError error = mf_classic_poller_sync_detect_type(nfc, &type);

    if(error == MfClassicErrorNone) {
        data->type = type;
        MfClassicDeviceKeys keys = {};

        size_t sector_count = config->use_card_sector_count ?
                                  mf_classic_get_total_sectors_num(data->type) :
                                  config->keys_count;
        if(sector_count > config->keys_count) {
            sector_count = config->keys_count;
        }

        for(size_t i = 0; i < sector_count; i++) {
            bit_lib_num_to_bytes_be(config->keys[i].a, sizeof(MfClassicKey), keys.key_a[i].data);
            FURI_BIT_SET(keys.key_a_mask, i);
            bit_lib_num_to_bytes_be(config->keys[i].b, sizeof(MfClassicKey), keys.key_b[i].data);
            FURI_BIT_SET(keys.key_b_mask, i);
        }

        error = mf_classic_poller_sync_read(nfc, &keys, data);
        if(error != MfClassicErrorNotPresent) {
            nfc_device_set_data(device, NfcProtocolMfClassic, data);
            is_read = (error == MfClassicErrorNone);
        }
    }

    mf_classic_free(data);
    return is_read;
}

static void ppk_ticket_data_init(TicketData* ticket) {
    furi_assert(ticket);
    ticket->departure_name = furi_string_alloc();
    ticket->destination_name = furi_string_alloc();
    ticket->trip_start_sta_name = furi_string_alloc();
    ticket->trip_end_sta_name = furi_string_alloc();
}

static void ppk_ticket_data_deinit(TicketData* ticket) {
    furi_assert(ticket);
    if(ticket->departure_name) {
        furi_string_free(ticket->departure_name);
        ticket->departure_name = NULL;
    }
    if(ticket->destination_name) {
        furi_string_free(ticket->destination_name);
        ticket->destination_name = NULL;
    }
    if(ticket->trip_start_sta_name) {
        furi_string_free(ticket->trip_start_sta_name);
        ticket->trip_start_sta_name = NULL;
    }
    if(ticket->trip_end_sta_name) {
        furi_string_free(ticket->trip_end_sta_name);
        ticket->trip_end_sta_name = NULL;
    }
}

bool ppk_parse(const NfcDevice* device, FuriString* parsed_data, const PpkCardConfig* config) {
    furi_assert(device);
    furi_assert(config);
    furi_assert(config->keys_count > PPK_VERIFY_SECTOR);

    const MfClassicData* data = nfc_device_get_data(device, NfcProtocolMfClassic);
    bool parsed = false;

    do {
        MfClassicSectorTrailer* sec_tr =
            mf_classic_get_sector_trailer_by_sector(data, PPK_VERIFY_SECTOR);
        uint64_t key = bit_lib_bytes_to_num_be(sec_tr->key_a.data, 6);
        if(key != config->keys[PPK_VERIFY_SECTOR].a) break;

        Storage* storage = furi_record_open(RECORD_STORAGE);
        TicketData primary_ticket = {0};
        ppk_ticket_data_init(&primary_ticket);
        ppk_extract_data(storage, data, config, &primary_ticket, false);

        if(config->format_accompany_card &&
           primary_ticket.departure_uic == primary_ticket.destination_uic) {
            config->format_accompany_card(&primary_ticket, parsed_data);
        } else {
            ppk_printf_transport_card(config, parsed_data, &primary_ticket, false);
        }

        const uint8_t second_ticket_marker = primary_ticket.second_ticket_marker;
        ppk_ticket_data_deinit(&primary_ticket);

        if(second_ticket_marker != 0) {
            TicketData secondary_ticket = {0};
            ppk_ticket_data_init(&secondary_ticket);

            ppk_extract_data(storage, data, config, &secondary_ticket, true);
            ppk_printf_transport_card(config, parsed_data, &secondary_ticket, true);
            ppk_ticket_data_deinit(&secondary_ticket);
        }

        furi_record_close(RECORD_STORAGE);
        parsed = true;
    } while(false);

    return parsed;
}
