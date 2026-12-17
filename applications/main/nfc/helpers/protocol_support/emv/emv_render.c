#include "emv_render.h"

#include "../../nfc_emv_parser.h"
#include <bit_lib.h>
#include <furi.h>
#include <storage/storage.h>

void nfc_render_emv_info(const EmvData* data, NfcProtocolFormatType format_type, FuriString* str) {
    nfc_render_emv_header(str);
    nfc_render_emv_uid(
        data->iso14443_4a_data->iso14443_3a_data->uid,
        data->iso14443_4a_data->iso14443_3a_data->uid_len,
        str);

    if(format_type == NfcProtocolFormatTypeFull) nfc_render_emv_extra(data, str);
}

void nfc_render_emv_header(FuriString* str) {
    furi_string_cat_printf(str, "\e#%s\n", "EMV");
}

void nfc_render_emv_uid(const uint8_t* uid, const uint8_t uid_len, FuriString* str) {
    if(uid_len == 0) return;

    furi_string_cat_printf(str, "UID: ");

    for(uint8_t i = 0; i < uid_len; i++) {
        furi_string_cat_printf(str, "%02X ", uid[i]);
    }

    furi_string_cat_printf(str, "\n");
}

void nfc_render_emv_data(const EmvData* data, FuriString* str) {
    nfc_render_emv_pan(data->emv_application.pan, data->emv_application.pan_len, str);
    nfc_render_emv_name(data->emv_application.application_name, str);
}

void nfc_render_emv_pan(const uint8_t* data, const uint8_t len, FuriString* str) {
    if(len == 0) return;

    FuriString* card_number = furi_string_alloc();
    for(uint8_t i = 0; i < len; i++) {
        if((i % 2 == 0) && (i != 0)) furi_string_cat_printf(card_number, " ");
        furi_string_cat_printf(card_number, "%02X", data[i]);
    }

    // Cut padding 'F' from card number
    furi_string_trim(card_number, "F");
    furi_string_cat(str, card_number);
    furi_string_free(card_number);

    furi_string_cat_printf(str, "\n");
}

void nfc_render_emv_currency(uint16_t cur_code, FuriString* str) {
    if(!cur_code) return;

    furi_string_cat_printf(str, "Currency code: %04X\n", cur_code);
}

void nfc_render_emv_country(uint16_t country_code, FuriString* str) {
    if(!country_code) return;

    furi_string_cat_printf(str, "Country code: %04X\n", country_code);
}

void nfc_render_emv_application(const EmvApplication* apl, FuriString* str) {
    const uint8_t len = apl->aid_len;

    furi_string_cat_printf(str, "AID: ");
    for(uint8_t i = 0; i < len; i++)
        furi_string_cat_printf(str, "%02X", apl->aid[i]);
    furi_string_cat_printf(str, "\n");
}

void nfc_render_emv_application_interchange_profile(const EmvApplication* apl, FuriString* str) {
    uint16_t data = bit_lib_bytes_to_num_be(apl->application_interchange_profile, 2);

    if(!data) {
        furi_string_cat_printf(str, "No Interchange profile found\n");
        return;
    }

    furi_string_cat_printf(str, "Interchange profile: ");
    for(uint8_t i = 0; i < 2; i++)
        furi_string_cat_printf(str, "%02X", apl->application_interchange_profile[i]);
    furi_string_cat_printf(str, "\n");
}

static int8_t emv_render_collect_code(uint16_t* codes, size_t* count, uint16_t code) {
    for(size_t i = 0; i < *count; i++) {
        if(codes[i] == code) {
            return (int8_t)i;
        }
    }
    furi_check(*count < NFC_EMV_PARSER_BATCH_MAX);
    const size_t idx = (*count)++;
    codes[idx] = code;
    return (int8_t)idx;
}

void nfc_render_emv_transactions(const EmvApplication* apl, FuriString* str) {
    if(apl->transaction_counter)
        furi_string_cat_printf(str, "Transactions count: %d\n", apl->transaction_counter);
    if(apl->last_online_atc)
        furi_string_cat_printf(str, "Last Online ATC: %d\n", apl->last_online_atc);

    const uint8_t len = MIN(apl->active_tr, COUNT_OF(apl->trans));
    if(!len) {
        furi_string_cat_printf(str, "No transactions info\n");
        return;
    }

    uint16_t currency_codes[NFC_EMV_PARSER_BATCH_MAX];
    FuriString* currency_names[NFC_EMV_PARSER_BATCH_MAX];
    size_t currency_count = 0;
    int8_t trans_currency_idx[NFC_EMV_PARSER_BATCH_MAX];

    uint16_t country_codes[NFC_EMV_PARSER_BATCH_MAX];
    FuriString* country_names[NFC_EMV_PARSER_BATCH_MAX];
    size_t country_count = 0;
    int8_t trans_country_idx[NFC_EMV_PARSER_BATCH_MAX];

    for(uint8_t i = 0; i < len; i++) {
        trans_currency_idx[i] = -1;
        trans_country_idx[i] = -1;
        if((!apl->trans[i].date) && (!apl->trans[i].amount)) continue;

        if(apl->trans[i].currency) {
            trans_currency_idx[i] =
                emv_render_collect_code(currency_codes, &currency_count, apl->trans[i].currency);
        }
        if(apl->trans[i].country) {
            trans_country_idx[i] =
                emv_render_collect_code(country_codes, &country_count, apl->trans[i].country);
        }
    }

    if(currency_count > 0 || country_count > 0) {
        for(size_t i = 0; i < currency_count; i++) {
            currency_names[i] = furi_string_alloc_set_str("UNK");
        }
        for(size_t i = 0; i < country_count; i++) {
            country_names[i] = furi_string_alloc_set_str("UNK");
        }

        Storage* storage = furi_record_open(RECORD_STORAGE);
        if(currency_count > 0) {
            nfc_emv_parser_get_currency_names(
                storage, currency_codes, currency_names, currency_count);
        }
        if(country_count > 0) {
            nfc_emv_parser_get_country_names(storage, country_codes, country_names, country_count);
        }
        furi_record_close(RECORD_STORAGE);
    }

    furi_string_cat_printf(str, "Transactions:\n");
    for(uint8_t i = 0; i < len; i++) {
        // If no date and amount - skip
        if((!apl->trans[i].date) && (!apl->trans[i].amount)) continue;
        // transaction counter
        furi_string_cat_printf(str, "\e#%d: ", apl->trans[i].atc);

        // Print transaction amount
        if(!apl->trans[i].amount) {
            furi_string_cat_printf(str, "???");
        } else {
            FURI_LOG_D("EMV Render", "Amount: %llX\n", apl->trans[i].amount);
            uint8_t amount_bytes[6];
            bit_lib_num_to_bytes_le(apl->trans[i].amount, 6, amount_bytes);

            bool junk = false;
            uint64_t amount = bit_lib_bytes_to_num_bcd(amount_bytes, 6, &junk);
            uint8_t amount_cents = amount % 100;

            furi_string_cat_printf(str, "%llu.%02u", amount / 100, amount_cents);
        }

        if(trans_currency_idx[i] >= 0) {
            furi_string_cat_printf(
                str, " %s\n", furi_string_get_cstr(currency_names[trans_currency_idx[i]]));
        }

        if(trans_country_idx[i] >= 0) {
            furi_string_cat_printf(
                str, "Country: %s\n", furi_string_get_cstr(country_names[trans_country_idx[i]]));
        }

        if(apl->trans[i].date)
            furi_string_cat_printf(
                str,
                "%02lx.%02lx.%02lx  ",
                apl->trans[i].date >> 16,
                (apl->trans[i].date >> 8) & 0xff,
                apl->trans[i].date & 0xff);

        if(apl->trans[i].time)
            furi_string_cat_printf(
                str,
                "%02lx:%02lx:%02lx",
                apl->trans[i].time & 0xff,
                (apl->trans[i].time >> 8) & 0xff,
                apl->trans[i].time >> 16);

        // Line break
        furi_string_cat_printf(str, "\n");
    }

    for(size_t i = 0; i < currency_count; i++) {
        furi_string_free(currency_names[i]);
    }
    for(size_t i = 0; i < country_count; i++) {
        furi_string_free(country_names[i]);
    }
}

void nfc_render_emv_extra(const EmvData* data, FuriString* str) {
    nfc_render_emv_application(&data->emv_application, str);
    nfc_render_emv_application_interchange_profile(&data->emv_application, str);

    nfc_render_emv_currency(data->emv_application.currency_code, str);
    nfc_render_emv_country(data->emv_application.country_code, str);
}
