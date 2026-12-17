#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include <storage/storage.h>

#define NFC_EMV_PARSER_BATCH_MAX 16U

/** Get EMV application name by number
 * @param storage Storage instance
 * @param aid - AID number array
 * @param aid_len - AID length
 * @param aid_name - string to keep AID name
 * @return - true if AID found, false otherwise
 */
bool nfc_emv_parser_get_aid_name(
    Storage* storage,
    const uint8_t* aid,
    uint8_t aid_len,
    FuriString* aid_name);

/** Get country name by country code
 * @param storage Storage instance
 * @param country_code - ISO 3166 country code
 * @param country_name - string to keep country name
 * @return - true if country found, false otherwise
 */
bool nfc_emv_parser_get_country_name(
    Storage* storage,
    uint16_t country_code,
    FuriString* country_name);

/** Get multiple country names by country codes in a single file pass
 * @param storage Storage instance
 * @param country_codes - array of up to NFC_EMV_PARSER_BATCH_MAX ISO 3166 country codes
 * @param country_names - array of output FuriString* pointers corresponding to each code
 * @param count - number of entries in country_codes and country_names
 * @return - number of slots resolved
 */
size_t nfc_emv_parser_get_country_names(
    Storage* storage,
    const uint16_t* country_codes,
    FuriString** country_names,
    size_t count);

/** Get currency name by currency code
 * @param storage Storage instance
 * @param currency_code - ISO 3166 currency code
 * @param currency_name - string to keep currency name
 * @return - true if currency found, false otherwise
 */
bool nfc_emv_parser_get_currency_name(
    Storage* storage,
    uint16_t currency_code,
    FuriString* currency_name);

/** Get multiple currency names by currency codes in a single file pass
 * @param storage Storage instance
 * @param currency_codes - array of up to NFC_EMV_PARSER_BATCH_MAX ISO 4217 currency codes
 * @param currency_names - array of output FuriString* pointers corresponding to each code
 * @param count - number of entries in currency_codes and currency_names
 * @return - number of slots resolved
 */
size_t nfc_emv_parser_get_currency_names(
    Storage* storage,
    const uint16_t* currency_codes,
    FuriString** currency_names,
    size_t count);
