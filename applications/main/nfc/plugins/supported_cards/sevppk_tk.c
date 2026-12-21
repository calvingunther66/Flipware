//Based on parsers written by Leptoptilos and Assasinfil. Also, thanks to WillyJL (<me@willyjl.dev>) for help!

#include "nfc_supported_card_plugin.h"
#include <flipper_application/flipper_application.h>
#include <storage/storage.h>
#include "../../api/ppk/ppk_util.h"

static const MfClassicKeyPair t_card_2k[] = {
    {.a = 0xFFFFFFFFFFFF, .b = 0xFFFFFFFFFFFF}, //0
    {.a = 0xFFFFFFFFFFFF, .b = 0xFFFFFFFFFFFF}, //1
    {.a = 0xFFFFFFFFFFFF, .b = 0xFFFFFFFFFFFF}, //2
    {.a = 0xFFFFFFFFFFFF, .b = 0xFFFFFFFFFFFF}, //3
    {.a = 0xFFFFFFFFFFFF, .b = 0xFFFFFFFFFFFF}, //4
    {.a = 0xFFFFFFFFFFFF, .b = 0xFFFFFFFFFFFF}, //5
    {.a = 0xFFFFFFFFFFFF, .b = 0xFFFFFFFFFFFF}, //6
    {.a = 0xFFFFFFFFFFFF, .b = 0xFFFFFFFFFFFF}, //7
    {.a = 0xFFFFFFFFFFFF, .b = 0xFFFFFFFFFFFF}, //8
    {.a = 0xFFFFFFFFFFFF, .b = 0xFFFFFFFFFFFF}, //9
    {.a = 0xFFFFFFFFFFFF, .b = 0xFFFFFFFFFFFF}, //10
    {.a = 0xFFFFFFFFFFFF, .b = 0xFFFFFFFFFFFF}, //11
    {.a = 0xFFFFFFFFFFFF, .b = 0xFFFFFFFFFFFF}, //12
    {.a = 0xFFFFFFFFFFFF, .b = 0xFFFFFFFFFFFF}, //13
    {.a = 0xFFFFFFFFFFFF, .b = 0xFFFFFFFFFFFF}, //14
    {.a = 0xFFFFFFFFFFFF, .b = 0xFFFFFFFFFFFF}, //15

    {.a = 0x061029A4A6A4, .b = 0xCF43E52FC23D}, //16
    {.a = 0xE09F2EC8229C, .b = 0x044D78B70F92}, //17
    {.a = 0x66843B4FF86E, .b = 0x4474EB131577}, //18
    {.a = 0x9AC9A9B5E809, .b = 0x558B8E45E568}, //19
    {.a = 0xC114DE1AD90F, .b = 0xA0A9033E2A09}, //20
    {.a = 0xF696EFFDD838, .b = 0xA38333EC3F72}, //21
    {.a = 0xAB50BDE9CD04, .b = 0x67991D678AED}, //22
    {.a = 0x9041DD7B236C, .b = 0x8A527C8CA237}, //23
    {.a = 0x7D40A5AA63D0, .b = 0x4A61C563DD8A}, //24
    {.a = 0x05D0520EC52B, .b = 0xB40BD14E6CB4}, //25
    {.a = 0x9354F1BFF80F, .b = 0xF99D40CBBA63}, //26
    {.a = 0x84132D9FD1AF, .b = 0x1BAA2563C14D}, //27
    {.a = 0x27A8E6436B01, .b = 0x4DB883715A5C}, //28
    {.a = 0x58B173568D26, .b = 0x2E4ADD66E35E}, //29
    {.a = 0x1BE71601E73C, .b = 0xB855F30C54FB}, //30
    {.a = 0xFFFFFFFFFFFF, .b = 0xFFFFFFFFFFFF}, //31

};

static const PpkCardConfig sev_tk_config = {
    .keys = t_card_2k,
    .keys_count = COUNT_OF(t_card_2k),
    .initial_type = MfClassicType1k,
    .use_card_sector_count = false,
    .asset_path = EXT_PATH("nfc/assets/sev_id.nfc"),
    .departure_fallback_prefix = "1f",
    .station_fallback_prefix = "1F",
    .card_name = "SevPPK",
    .exit_status_byte = 0x1F,
    .second_ticket_header_newline = false,
    .twenty_rides_trailing_dot = false,
    .unknown_first_marker_newline = false,
    .valid_thru_trailing_newline = true,
    .not_used_prints_ppk_cnt = false,
    .pass_status_leading_newline = false,
    .format_accompany_card = NULL,
};

static bool sev_tk_verify(Nfc* nfc) {
    return ppk_verify(nfc, &sev_tk_config);
}

static bool sev_tk_read(Nfc* nfc, NfcDevice* device) {
    return ppk_read(nfc, device, &sev_tk_config);
}

static bool sev_tk_parse(const NfcDevice* device, FuriString* parsed_data) {
    return ppk_parse(device, parsed_data, &sev_tk_config);
}

static const NfcSupportedCardsPlugin sev_tk_plugin = {
    .protocol = NfcProtocolMfClassic,
    .verify = sev_tk_verify,
    .read = sev_tk_read,
    .parse = sev_tk_parse,
};

static const FlipperAppPluginDescriptor sev_tk_plugin_descriptor = {
    .appid = NFC_SUPPORTED_CARD_PLUGIN_APP_ID,
    .ep_api_version = NFC_SUPPORTED_CARD_PLUGIN_API_VERSION,
    .entry_point = &sev_tk_plugin,
};

const FlipperAppPluginDescriptor* sev_tk_plugin_ep(void) {
    return &sev_tk_plugin_descriptor;
}
