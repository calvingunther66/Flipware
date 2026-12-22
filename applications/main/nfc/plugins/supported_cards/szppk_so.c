//Based on parsers written by Leptoptilos and Assasinfil. Also, thanks to WillyJL (<me@willyjl.dev>) for help!

#include "nfc_supported_card_plugin.h"
#include <flipper_application/flipper_application.h>
#include <storage/storage.h>
#include "../../api/ppk/ppk_util.h"

static const MfClassicKeyPair so_card_2k[] = {
    {.a = 0xFFFFFFFFFFFF, .b = 0xB0B7B5B8B4B5}, //0
    {.a = 0xFFFFFFFFFFFF, .b = 0xB0B6B2B9B8B7}, //1
    {.a = 0xFFFFFFFFFFFF, .b = 0xB0B2B4B4B4B0}, //2
    {.a = 0xFFFFFFFFFFFF, .b = 0xB0B3B5B2B2B2}, //3
    {.a = 0xFFFFFFFFFFFF, .b = 0xB0B8B4B8B0B9}, //4
    {.a = 0xFFFFFFFFFFFF, .b = 0xB0B3B7B9B8B6}, //5
    {.a = 0xFFFFFFFFFFFF, .b = 0xB0B6B5B5B5B6}, //6
    {.a = 0xFFFFFFFFFFFF, .b = 0xB0B7B0B0B2B0}, //7
    {.a = 0xFFFFFFFFFFFF, .b = 0xB0B1B1B2B8B0}, //8
    {.a = 0xFFFFFFFFFFFF, .b = 0xB0B0B1B8B3B2}, //9
    {.a = 0xFFFFFFFFFFFF, .b = 0xB0B0B0B3B1B8}, //10
    {.a = 0xFFFFFFFFFFFF, .b = 0xB0B2B6B7B5B2}, //11
    {.a = 0xFFFFFFFFFFFF, .b = 0xB0B9B2B0B2B0}, //12
    {.a = 0xFFFFFFFFFFFF, .b = 0xB0B7B8B8B7B3}, //13
    {.a = 0xFFFFFFFFFFFF, .b = 0xB0B3B4B9B2B0}, //14
    {.a = 0xFFFFFFFFFFFF, .b = 0xB0B7B2B0B0B9}, //15
    {.a = 0xA94CAB611187, .b = 0x389109BD1D82}, //16
    {.a = 0xBF4280329F11, .b = 0x28D9EDD2096D}, //17
    {.a = 0xDE6BD90BD6B0, .b = 0x94866C16E9A4}, //18
    {.a = 0x2EA9493CAA7C, .b = 0x5068BCE2BC1C}, //19
    {.a = 0x15A41BA53F6C, .b = 0x3BD3CF43571C}, //20
    {.a = 0x1290FFD80DB5, .b = 0xD821B7916B7E}, //21
    {.a = 0x68C1A07E96A9, .b = 0x2B3323E75750}, //22
    {.a = 0xC699831AB307, .b = 0xCD7F7E9111F1}, //23
    {.a = 0x4E5884BF23E9, .b = 0x2287812A6AEE}, //24
    {.a = 0xC55212F716DC, .b = 0x594E368CCEFF}, //25
    {.a = 0x6EF127E674B1, .b = 0xDD21C8D3E0B9}, //26
    {.a = 0xFB79FAF4B55C, .b = 0xFE52B3B2A93B}, //27
    {.a = 0x6CF85CDFF647, .b = 0xCCAD7C41FC8A}, //28
    {.a = 0x591F6C130F91, .b = 0x2D2B734ECF91}, //29
    {.a = 0xEEB83529B79B, .b = 0xCB14E70EBA38}, //30
    {.a = 0xFFFFFFFFFFFF, .b = 0xB0B1B2B3B4B5}, //31
};

static void szppk_so_printf_accompany_card(const TicketData* ticket, FuriString* parsed_data) {
    if(ticket->departure_uic == 0x0000) {
        furi_string_cat_printf(
            parsed_data,
            "\e#Unknown SZPPK Card\n   NO TICKET DATA FOUND \n\nTHE TICKET IS NOT ISSUED\nOR LAYOUT IS UNKNOWN\n");
        return;
    } else {
        furi_string_cat_printf(
            parsed_data,
            "\e#SZPPK Accompany Card\nValid on: %02d-%02d-%04d\nStation: > %s\n",
            ticket->valid_from.day,
            ticket->valid_from.month,
            ticket->valid_from.year,
            furi_string_get_cstr(ticket->departure_name));

        switch(ticket->current_status) {
        case 0x00:
            furi_string_cat_printf(
                parsed_data, "Status:> NOT USED\nPPK CNT: %03d\n", ticket->ppk_cnt);
            break;
        case 0x80:
            furi_string_cat_printf(
                parsed_data,
                "Status:> ENTERED STATION\nChecked in at:> %02d:%02d\nPPK CNT: %03d\n",
                ticket->tap_time.hour,
                ticket->tap_time.minute,
                ticket->ppk_cnt);
            break;
        case 0x1E:
            furi_string_cat_printf(
                parsed_data,
                "Status:> EXITED STATION\nChecked out at:> %02d:%02d\nPPK CNT: %03d\n",
                ticket->tap_time.hour,
                ticket->tap_time.minute,
                ticket->ppk_cnt);
            break;
        default:
            furi_string_cat_printf(
                parsed_data, "Status:> UNKNOWN\nPPK CNT: %03d\n", ticket->ppk_cnt);
            break;
        }
    }
}

static const PpkCardConfig szppk_so_config = {
    .keys = so_card_2k,
    .keys_count = COUNT_OF(so_card_2k),
    .initial_type = MfClassicType1k,
    .use_card_sector_count = false,
    .asset_path = EXT_PATH("nfc/assets/sz_id.nfc"),
    .departure_fallback_prefix = "1E",
    .station_fallback_prefix = "1E",
    .card_name = "SZPPK",
    .exit_status_byte = 0x1E,
    .second_ticket_header_newline = true,
    .twenty_rides_trailing_dot = true,
    .unknown_first_marker_newline = true,
    .valid_thru_trailing_newline = false,
    .not_used_prints_ppk_cnt = true,
    .pass_status_leading_newline = true,
    .format_accompany_card = szppk_so_printf_accompany_card,
};

static bool szppk_so_verify(Nfc* nfc) {
    return ppk_verify(nfc, &szppk_so_config);
}

static bool szppk_so_read(Nfc* nfc, NfcDevice* device) {
    return ppk_read(nfc, device, &szppk_so_config);
}

static bool szppk_so_parse(const NfcDevice* device, FuriString* parsed_data) {
    return ppk_parse(device, parsed_data, &szppk_so_config);
}

static const NfcSupportedCardsPlugin szppk_so_plugin = {
    .protocol = NfcProtocolMfClassic,
    .verify = szppk_so_verify,
    .read = szppk_so_read,
    .parse = szppk_so_parse,
};

static const FlipperAppPluginDescriptor szppk_so_plugin_descriptor = {
    .appid = NFC_SUPPORTED_CARD_PLUGIN_APP_ID,
    .ep_api_version = NFC_SUPPORTED_CARD_PLUGIN_API_VERSION,
    .entry_point = &szppk_so_plugin,
};

const FlipperAppPluginDescriptor* szppk_so_plugin_ep(void) {
    return &szppk_so_plugin_descriptor;
}
