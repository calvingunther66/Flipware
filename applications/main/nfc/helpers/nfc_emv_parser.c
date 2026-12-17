#include "nfc_emv_parser.h"
#include <flipper_format/flipper_format.h>
#include <flipper_format/flipper_format_i.h>
#include <toolbox/stream/stream.h>
#include <stdio.h>
#include <string.h>

static const char* nfc_resources_header = "Flipper EMV resources";
static const uint32_t nfc_resources_file_version = 1;

static bool nfc_emv_parser_search_data(
    Storage* storage,
    const char* file_name,
    FuriString* key,
    FuriString* data) {
    bool parsed = false;
    FlipperFormat* file = flipper_format_file_alloc(storage);
    FuriString* temp_str;
    temp_str = furi_string_alloc();

    do {
        // Open file
        if(!flipper_format_file_open_existing(file, file_name)) break;
        // Read file header and version
        uint32_t version = 0;
        if(!flipper_format_read_header(file, temp_str, &version)) break;
        if(furi_string_cmp_str(temp_str, nfc_resources_header) ||
           (version != nfc_resources_file_version))
            break;
        if(!flipper_format_read_string(file, furi_string_get_cstr(key), data)) break;
        parsed = true;
    } while(false);

    furi_string_free(temp_str);
    flipper_format_free(file);
    return parsed;
}

static size_t nfc_emv_parser_match_line(
    const FuriString* line,
    const char keys[NFC_EMV_PARSER_BATCH_MAX][5],
    FuriString** names,
    bool resolved[NFC_EMV_PARSER_BATCH_MAX],
    size_t count) {
    const char* str = furi_string_get_cstr(line);
    const size_t len = furi_string_size(line);
    if(len < 7 || str[0] == '#' || str[4] != ':' || str[5] != ' ') {
        return 0;
    }

    size_t matched = 0;
    for(size_t i = 0; i < count; i++) {
        if(!resolved[i] && memcmp(str, keys[i], 4) == 0) {
            furi_string_set_strn(names[i], str + 6, len - 6);
            resolved[i] = true;
            matched++;
        }
    }
    return matched;
}

static size_t nfc_emv_parser_search_codes(
    Storage* storage,
    const char* file_name,
    const uint16_t* codes,
    FuriString** names,
    size_t count) {
    furi_assert(storage);
    if(count == 0) return 0;

    furi_check(count <= NFC_EMV_PARSER_BATCH_MAX);
    furi_assert(codes);
    furi_assert(names);

    char keys[NFC_EMV_PARSER_BATCH_MAX][5];
    bool resolved[NFC_EMV_PARSER_BATCH_MAX] = {false};
    for(size_t i = 0; i < count; i++) {
        furi_assert(names[i]);
        snprintf(keys[i], sizeof(keys[i]), "%04X", codes[i]);
    }

    size_t resolved_count = 0;
    FlipperFormat* file = flipper_format_file_alloc(storage);
    FuriString* line = furi_string_alloc();

    do {
        if(!flipper_format_file_open_existing(file, file_name)) break;
        uint32_t version = 0;
        if(!flipper_format_read_header(file, line, &version)) break;
        if(furi_string_cmp_str(line, nfc_resources_header) ||
           (version != nfc_resources_file_version)) {
            break;
        }

        Stream* stream = flipper_format_get_raw_stream(file);
        while(resolved_count < count && !stream_eof(stream)) {
            furi_string_reset(line);
            uint8_t c = 0;
            while(stream_read(stream, &c, 1) == 1) {
                if(c == '\n') {
                    break;
                } else if(c != '\r') {
                    furi_string_push_back(line, (char)c);
                }
            }
            if(furi_string_size(line) == 0) continue;
            resolved_count += nfc_emv_parser_match_line(line, keys, names, resolved, count);
        }
    } while(false);

    furi_string_free(line);
    flipper_format_free(file);
    return resolved_count;
}

bool nfc_emv_parser_get_aid_name(
    Storage* storage,
    const uint8_t* aid,
    uint8_t aid_len,
    FuriString* aid_name) {
    furi_assert(storage);
    bool parsed = false;
    FuriString* key;
    key = furi_string_alloc();
    for(uint8_t i = 0; i < aid_len; i++) {
        furi_string_cat_printf(key, "%02X", aid[i]);
    }
    if(nfc_emv_parser_search_data(storage, EXT_PATH("nfc/assets/aid.nfc"), key, aid_name)) {
        parsed = true;
    }
    furi_string_free(key);
    return parsed;
}

bool nfc_emv_parser_get_country_name(
    Storage* storage,
    uint16_t country_code,
    FuriString* country_name) {
    return nfc_emv_parser_get_country_names(storage, &country_code, &country_name, 1) == 1;
}

size_t nfc_emv_parser_get_country_names(
    Storage* storage,
    const uint16_t* country_codes,
    FuriString** country_names,
    size_t count) {
    return nfc_emv_parser_search_codes(
        storage, EXT_PATH("nfc/assets/country_code.nfc"), country_codes, country_names, count);
}

bool nfc_emv_parser_get_currency_name(
    Storage* storage,
    uint16_t currency_code,
    FuriString* currency_name) {
    return nfc_emv_parser_get_currency_names(storage, &currency_code, &currency_name, 1) == 1;
}

size_t nfc_emv_parser_get_currency_names(
    Storage* storage,
    const uint16_t* currency_codes,
    FuriString** currency_names,
    size_t count) {
    return nfc_emv_parser_search_codes(
        storage, EXT_PATH("nfc/assets/currency_code.nfc"), currency_codes, currency_names, count);
}
