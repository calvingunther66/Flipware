//Based on parsers written by Leptoptilos and Assasinfil. Also, thanks to WillyJL (<me@willyjl.dev>) for help!

#include "nfc_supported_card_plugin.h"
#include <flipper_application/flipper_application.h>
#include <storage/storage.h>
#include "../../api/ppk/ppk_util.h"

static const MfClassicKeyPair t_card_4k[] = {
    {.a = 0xFFFFFFFFFFFF, .b = 0xB0B4B2B1B3B6}, //0
    {.a = 0xFFFFFFFFFFFF, .b = 0xB0B5B2B4B9B0}, //1
    {.a = 0xFFFFFFFFFFFF, .b = 0xB0B8B4B6B1B3}, //2
    {.a = 0xFFFFFFFFFFFF, .b = 0xB0B0B3B8B5B7}, //3
    {.a = 0xFFFFFFFFFFFF, .b = 0xB0B0B6B4B2B8}, //4
    {.a = 0xFFFFFFFFFFFF, .b = 0xB0B1B4B5B3B8}, //5
    {.a = 0xFFFFFFFFFFFF, .b = 0xB0B0B8B1B7B8}, //6
    {.a = 0xFFFFFFFFFFFF, .b = 0xB0B1B5B1B8B1}, //7
    {.a = 0xFFFFFFFFFFFF, .b = 0xB0B0B6B4B8B7}, //8
    {.a = 0xFFFFFFFFFFFF, .b = 0xB0B9B2B9B2B4}, //9
    {.a = 0xFFFFFFFFFFFF, .b = 0xB0B1B1B8B0B6}, //10
    {.a = 0xFFFFFFFFFFFF, .b = 0xB0B7B8B9B5B5}, //11
    {.a = 0xFFFFFFFFFFFF, .b = 0xB0B0B7B1B0B0}, //12
    {.a = 0xFFFFFFFFFFFF, .b = 0xB0B9B2B8B3B2}, //13
    {.a = 0xFFFFFFFFFFFF, .b = 0xB0B4B1B0B4B6}, //14
    {.a = 0xFFFFFFFFFFFF, .b = 0xB0B4B2B5B4B8}, //15
    {.a = 0x684CE8377AB8, .b = 0x91888D728D9E}, //16
    {.a = 0xF462ED255B44, .b = 0x0D40620AC610}, //17
    {.a = 0xF1E8FD5B5C9F, .b = 0xABB5763550B0}, //18
    {.a = 0xE9E3265B45B1, .b = 0x11D848B26034}, //19
    {.a = 0xAEA3755DFA82, .b = 0x36D1BAC1395E}, //20
    {.a = 0x83F58B205854, .b = 0x967DAFCF2674}, //21
    {.a = 0x5CDF18E68A75, .b = 0x1689C175B14E}, //22
    {.a = 0x126DC25C5D53, .b = 0x346B03AF1FF3}, //23
    {.a = 0xF1B013C4495C, .b = 0x74CE14DBC71F}, //24
    {.a = 0xA5FE4FAD0269, .b = 0x0025FEA845E5}, //25
    {.a = 0x43080428049C, .b = 0x2E91BB6F511E}, //26
    {.a = 0x4F44A08C51BC, .b = 0xE44CC58DF833}, //27
    {.a = 0x3FEC92F652BE, .b = 0x942039006B83}, //28
    {.a = 0x3A3BE5B635FA, .b = 0xFC564425A9BA}, //29
    {.a = 0x78C9E1C688BB, .b = 0xA29E362B22F3}, //30
    {.a = 0xFFFFFFFFFFFF, .b = 0xB0B1B2B3B4B5}, //31
    {.a = 0xFFFFFFFFFFFF, .b = 0xB0B1B2B3B4B5}, //32
    {.a = 0xFFFFFFFFFFFF, .b = 0xB0B1B2B3B4B5}, //33
    {.a = 0xFFFFFFFFFFFF, .b = 0xB0B1B2B3B4B5}, //34
    {.a = 0xFFFFFFFFFFFF, .b = 0xB0B1B2B3B4B5}, //35
    {.a = 0xFFFFFFFFFFFF, .b = 0xB0B1B2B3B4B5}, //36
    {.a = 0xFFFFFFFFFFFF, .b = 0xB0B1B2B3B4B5}, //37
    {.a = 0xFFFFFFFFFFFF, .b = 0xB0B1B2B3B4B5}, //38
    {.a = 0xFFFFFFFFFFFF, .b = 0xB0B1B2B3B4B5}, //39
};

static const PpkCardConfig sk_tk_config = {
    .keys = t_card_4k,
    .keys_count = COUNT_OF(t_card_4k),
    .initial_type = MfClassicType4k,
    .use_card_sector_count = true,
    .asset_path = EXT_PATH("nfc/assets/sk_id.nfc"),
    .departure_fallback_prefix = "1f",
    .station_fallback_prefix = "1F",
    .card_name = "SKPPK",
    .exit_status_byte = 0x1F,
    .second_ticket_header_newline = true,
    .twenty_rides_trailing_dot = true,
    .unknown_first_marker_newline = true,
    .valid_thru_trailing_newline = true,
    .not_used_prints_ppk_cnt = false,
    .pass_status_leading_newline = false,
    .format_accompany_card = NULL,
};

static bool sk_tk_verify(Nfc* nfc) {
    return ppk_verify(nfc, &sk_tk_config);
}

static bool sk_tk_read(Nfc* nfc, NfcDevice* device) {
    return ppk_read(nfc, device, &sk_tk_config);
}

static bool sk_tk_parse(const NfcDevice* device, FuriString* parsed_data) {
    return ppk_parse(device, parsed_data, &sk_tk_config);
}

static const NfcSupportedCardsPlugin sk_tk_plugin = {
    .protocol = NfcProtocolMfClassic,
    .verify = sk_tk_verify,
    .read = sk_tk_read,
    .parse = sk_tk_parse,
};

static const FlipperAppPluginDescriptor sk_tk_plugin_descriptor = {
    .appid = NFC_SUPPORTED_CARD_PLUGIN_APP_ID,
    .ep_api_version = NFC_SUPPORTED_CARD_PLUGIN_API_VERSION,
    .entry_point = &sk_tk_plugin,
};

const FlipperAppPluginDescriptor* sk_tk_plugin_ep(void) {
    return &sk_tk_plugin_descriptor;
}
