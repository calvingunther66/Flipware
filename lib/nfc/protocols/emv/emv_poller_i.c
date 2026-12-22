#include "emv_poller_i.h"
#include "protocols/emv/emv.h"

#define TAG "EMVPoller"

#define EMV_TLV_MAX_DEPTH (8U)

typedef struct {
    uint16_t tag;
    uint8_t len;
    const uint8_t* data;
} EmvPdolEntry;

#define EMV_PDOL_ENTRY(tag_val, ...)                   \
    {                                                  \
        .tag = (tag_val),                              \
        .len = sizeof((const uint8_t[]){__VA_ARGS__}), \
        .data = (const uint8_t[]){__VA_ARGS__},        \
    }

// "Terminal" parameters, which could be requested by card
static const EmvPdolEntry pdol_values[] = {
    EMV_PDOL_ENTRY(0x9F59, 0xC8, 0x80, 0x00), // Terminal transaction information
    EMV_PDOL_ENTRY(0x9F5A, 0x00), // Terminal transaction type
    EMV_PDOL_ENTRY(0x9F58, 0x01), // Merchant type indicator
    EMV_PDOL_ENTRY(0x9F66, 0x79, 0x00, 0x40, 0x80), // Terminal transaction qualifiers
    EMV_PDOL_ENTRY(0x9F40, 0x79, 0x00, 0x40, 0x80, 0x00), // Additional terminal capabilities
    EMV_PDOL_ENTRY(0x9F02, 0x00, 0x00, 0x00, 0x10, 0x00, 0x00), // Amount, authorised
    EMV_PDOL_ENTRY(0x9F03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00), // Amount
    EMV_PDOL_ENTRY(0x9F1A, 0x01, 0x24), // Terminal country code
    EMV_PDOL_ENTRY(0x5F2A, 0x01, 0x24), // Transaction currency code
    EMV_PDOL_ENTRY(0x95, 0x00, 0x00, 0x00, 0x00, 0x00), // Terminal verification results
    EMV_PDOL_ENTRY(0x9A, 0x19, 0x01, 0x01), // Transaction date
    EMV_PDOL_ENTRY(0x9C, 0x00), // Transaction type
    EMV_PDOL_ENTRY(0x98, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0), // Transaction cert
    EMV_PDOL_ENTRY(0x9F37, 0x82, 0x3D, 0xDE, 0x7A), // Unpredictable number
};

EmvError emv_process_error(Iso14443_4aError error) {
    switch(error) {
    case Iso14443_4aErrorNone:
        return EmvErrorNone;
    case Iso14443_4aErrorNotPresent:
        return EmvErrorNotPresent;
    case Iso14443_4aErrorTimeout:
        return EmvErrorTimeout;
    default:
        return EmvErrorProtocol;
    }
}

static void emv_trace(EmvPoller* instance, const char* message) {
    if(furi_log_get_level() == FuriLogLevelTrace) {
        FURI_LOG_T(TAG, "%s", message);

        printf("TX: ");
        size_t size = bit_buffer_get_size_bytes(instance->tx_buffer);
        for(size_t i = 0; i < size; i++) {
            printf("%02X ", bit_buffer_get_byte(instance->tx_buffer, i));
        }

        printf("\r\nRX: ");
        size = bit_buffer_get_size_bytes(instance->rx_buffer);
        for(size_t i = 0; i < size; i++) {
            printf("%02X ", bit_buffer_get_byte(instance->rx_buffer, i));
        }
        printf("\r\n");
    }
}

static bool
    emv_decode_tlv_tag(const uint8_t* buff, uint16_t tag, size_t tlen, EmvApplication* app) {
    switch(tag) {
    case EMV_TAG_LOG_FMT:
        if(tlen > sizeof(app->log_fmt)) return false;
        if(tlen > 0) memcpy(app->log_fmt, buff, tlen);
        app->log_fmt_len = tlen;
        FURI_LOG_T(TAG, "found EMV_TAG_LOG_FMT %X: len %zu", tag, tlen);
        break;
    case EMV_TAG_GPO_FMT1: {
        // skip 2-byte AIP
        if(tlen < 2) return false;
        size_t afl_len = tlen - 2;
        if(afl_len > sizeof(app->afl.data)) return false;
        if(afl_len > 0) memcpy(app->afl.data, buff + 2, afl_len);
        app->afl.size = afl_len;
        FURI_LOG_T(TAG, "found EMV_TAG_GPO_FMT1 %X: ", tag);
        break;
    }
    case EMV_TAG_AID:
        if(tlen > sizeof(app->aid)) return false;
        app->aid_len = tlen;
        if(tlen > 0) memcpy(app->aid, buff, tlen);
        FURI_LOG_T(TAG, "found EMV_TAG_AID %X: ", tag);
        for(size_t x = 0; x < tlen; x++) {
            FURI_LOG_RAW_T("%02X ", app->aid[x]);
        }
        FURI_LOG_RAW_T("\r\n");
        break;
    case EMV_TAG_PRIORITY:
        if(tlen != sizeof(app->priority)) return false;
        app->priority = buff[0];
        FURI_LOG_T(TAG, "found EMV_TAG_APP_PRIORITY %X: %d", tag, app->priority);
        break;
    case EMV_TAG_APPL_INTERCHANGE_PROFILE:
        if(tlen != sizeof(app->application_interchange_profile)) return false;
        memcpy(app->application_interchange_profile, buff, tlen);
        FURI_LOG_T(TAG, "found EMV_TAG_APPL_INTERCHANGE_PROFILE %x: ", tag);
        for(size_t x = 0; x < tlen; x++) {
            FURI_LOG_RAW_T("%02X ", app->application_interchange_profile[x]);
        }
        FURI_LOG_RAW_T("\r\n");
        break;
    case EMV_TAG_APPL_LABEL:
        if(tlen >= sizeof(app->application_label)) return false;
        if(tlen > 0) memcpy(app->application_label, buff, tlen);
        app->application_label[tlen] = '\0';
        FURI_LOG_T(TAG, "found EMV_TAG_APPL_LABEL %x: %s", tag, app->application_label);
        break;
    case EMV_TAG_APPL_NAME:
        if(tlen >= sizeof(app->application_name)) return false;
        if(tlen > 0) memcpy(app->application_name, buff, tlen);
        app->application_name[tlen] = '\0';
        FURI_LOG_T(TAG, "found EMV_TAG_APPL_NAME %x: %s", tag, app->application_name);
        break;
    case EMV_TAG_APPL_EFFECTIVE:
        if(tlen != 3) return false;
        app->effective_year = buff[0];
        app->effective_month = buff[1];
        app->effective_day = buff[2];
        FURI_LOG_T(TAG, "found EMV_TAG_APPL_ISSUE %x:", tag);
        break;
    case EMV_TAG_PDOL:
        if(tlen > sizeof(app->pdol.data)) return false;
        if(tlen > 0) memcpy(app->pdol.data, buff, tlen);
        app->pdol.size = tlen;
        FURI_LOG_T(TAG, "found EMV_TAG_PDOL %x (len=%zu)", tag, tlen);
        break;
    case EMV_TAG_AFL:
        if(tlen > sizeof(app->afl.data)) return false;
        if(tlen > 0) memcpy(app->afl.data, buff, tlen);
        app->afl.size = tlen;
        FURI_LOG_T(TAG, "found EMV_TAG_AFL %x (len=%zu)", tag, tlen);
        break;
    // Tracks data https://murdoch.is/papers/defcon20emvdecode.pdf
    case EMV_TAG_TRACK_1_EQUIV: {
        // Contain PAN and expire date
        char track_1_equiv[80];
        if(tlen >= sizeof(track_1_equiv)) return false;
        if(tlen > 0) memcpy(track_1_equiv, buff, tlen);
        track_1_equiv[tlen] = '\0';
        FURI_LOG_T(TAG, "found EMV_TAG_TRACK_1_EQUIV %x : %s", tag, track_1_equiv);
        break;
    }
    case EMV_TAG_TRACK_2_DATA:
    case EMV_TAG_TRACK_2_EQUIV: {
        char track_2_equiv[41];
        if(tlen * 2 >= sizeof(track_2_equiv)) return false;

        FURI_LOG_T(TAG, "found EMV_TAG_TRACK_2 %X", tag);
        // 0xD0 delimits PAN from expiry (YYMM)
        for(size_t x = 1; x + 3 < tlen; x++) {
            if(buff[x + 1] > 0xD0) {
                if(x + 1 > sizeof(app->pan)) return false;
                memcpy(app->pan, buff, x + 1);
                app->pan_len = x + 1;
                app->exp_year = (uint8_t)((buff[x + 1] << 4) | (buff[x + 2] >> 4));
                app->exp_month = (uint8_t)((buff[x + 2] << 4) | (buff[x + 3] >> 4));
                break;
            }
        }

        // Convert 4-bit to ASCII representation
        size_t track_2_equiv_len = 0;
        for(size_t x = 0; x < tlen; x++) {
            char top = (buff[x] >> 4) + '0';
            char bottom = (buff[x] & 0x0F) + '0';
            track_2_equiv[x * 2] = top;
            track_2_equiv_len++;
            if(top == '?') break;
            track_2_equiv[x * 2 + 1] = bottom;
            track_2_equiv_len++;
            if(bottom == '?') break;
        }
        track_2_equiv[track_2_equiv_len] = '\0';
        FURI_LOG_T(TAG, "found EMV_TAG_TRACK_2 %X : %s", tag, track_2_equiv);
        break;
    }
    case EMV_TAG_CARDHOLDER_NAME: {
        // Cards may send up to 26 bytes, usually space padded: keep what fits
        if(tlen >= sizeof(app->cardholder_name)) tlen = sizeof(app->cardholder_name) - 1;
        if(strlen(app->cardholder_name) > tlen) break;
        if(tlen > 0) memcpy(app->cardholder_name, buff, tlen);
        app->cardholder_name[tlen] = '\0';

        // use space char as terminator
        for(size_t j = 0; j < tlen; j++) {
            if(app->cardholder_name[j] == 0x20) {
                app->cardholder_name[j] = '\0';
                break;
            }
        }

        FURI_LOG_T(TAG, "found EMV_TAG_CARDHOLDER_NAME %x: %s", tag, app->cardholder_name);
        break;
    }
    case EMV_TAG_PAN:
        if(tlen > sizeof(app->pan)) return false;
        if(tlen > 0) memcpy(app->pan, buff, tlen);
        app->pan_len = tlen;
        FURI_LOG_T(TAG, "found EMV_TAG_PAN %x", tag);
        break;
    case EMV_TAG_EXP_DATE:
        if(tlen != 3) return false;
        app->exp_year = buff[0];
        app->exp_month = buff[1];
        app->exp_day = buff[2];
        FURI_LOG_T(TAG, "found EMV_TAG_EXP_DATE %x", tag);
        break;
    case EMV_TAG_CURRENCY_CODE:
        if(tlen != 2) return false;
        app->currency_code = ((uint16_t)buff[0] << 8) | buff[1];
        FURI_LOG_T(TAG, "found EMV_TAG_CURRENCY_CODE %x", tag);
        break;
    case EMV_TAG_COUNTRY_CODE:
        if(tlen != 2) return false;
        app->country_code = ((uint16_t)buff[0] << 8) | buff[1];
        FURI_LOG_T(TAG, "found EMV_TAG_COUNTRY_CODE %x", tag);
        break;
    case EMV_TAG_LOG_ENTRY:
        if(tlen != 2) return false;
        app->log_sfi = buff[0];
        app->log_records = buff[1];
        FURI_LOG_T(
            TAG,
            "found EMV_TAG_LOG_ENTRY %x: sfi 0x%x, records %d",
            tag,
            app->log_sfi,
            app->log_records);
        break;
    case EMV_TAG_LAST_ONLINE_ATC:
        if(tlen != 2) return false;
        app->last_online_atc = ((uint16_t)buff[0] << 8) | buff[1];
        break;
    case EMV_TAG_ATC:
        if(tlen != 2) return false;
        if(app->saving_trans_list) {
            if(app->active_tr >= COUNT_OF(app->trans)) return false;
            app->trans[app->active_tr].atc = ((uint16_t)buff[0] << 8) | buff[1];
        } else {
            app->transaction_counter = ((uint16_t)buff[0] << 8) | buff[1];
        }
        break;
    case EMV_TAG_LOG_AMOUNT:
        if(app->active_tr >= COUNT_OF(app->trans) ||
           tlen > sizeof(app->trans[app->active_tr].amount)) {
            return false;
        }
        if(tlen > 0) memcpy(&app->trans[app->active_tr].amount, buff, tlen);
        break;
    case EMV_TAG_LOG_COUNTRY:
        if(app->active_tr >= COUNT_OF(app->trans) || tlen != 2) return false;
        app->trans[app->active_tr].country = ((uint16_t)buff[0] << 8) | buff[1];
        break;
    case EMV_TAG_LOG_CURRENCY:
        if(app->active_tr >= COUNT_OF(app->trans) || tlen != 2) return false;
        app->trans[app->active_tr].currency = ((uint16_t)buff[0] << 8) | buff[1];
        break;
    case EMV_TAG_LOG_DATE:
        if(app->active_tr >= COUNT_OF(app->trans) ||
           tlen > sizeof(app->trans[app->active_tr].date)) {
            return false;
        }
        if(tlen > 0) memcpy(&app->trans[app->active_tr].date, buff, tlen);
        break;
    case EMV_TAG_LOG_TIME:
        if(app->active_tr >= COUNT_OF(app->trans) ||
           tlen > sizeof(app->trans[app->active_tr].time)) {
            return false;
        }
        if(tlen > 0) memcpy(&app->trans[app->active_tr].time, buff, tlen);
        break;
    case EMV_TAG_PIN_TRY_COUNTER:
        if(tlen != 1) return false;
        app->pin_try_counter = buff[0];
        FURI_LOG_T(TAG, "found EMV_TAG_PIN_TRY_COUNTER %x: %d", tag, app->pin_try_counter);
        break;
    default:
        break;
    }
    return true;
}

static bool emv_response_error(const uint8_t* buff, size_t len) {
    if((len == 2) && ((buff[0] >> 4) == 6)) {
        switch(buff[0]) {
        case EMV_TAG_RESP_BUF_SIZE:
            FURI_LOG_T(TAG, " Wrong length. Read %02X bytes", buff[1]);
            // Need to request SFI again with this length value
            return true;
        case EMV_TAG_RESP_BYTES_AVAILABLE:
            FURI_LOG_T(TAG, " Bytes available: %02X", buff[1]);
            // Need to request one more time
            return true;

        default:
            FURI_LOG_T(TAG, " Error/warning code: %02X %02X", buff[0], buff[1]);
            return true;
        }
    }
    return false;
}

static bool emv_parse_tag(const uint8_t* buff, size_t len, uint16_t* t, size_t* tl, size_t* off) {
    size_t i = *off;
    uint16_t tag = 0;
    size_t tlen = 0;

    if(i >= len) return false;
    uint8_t first_byte = buff[i];

    if((first_byte & 0x1F) == 0x1F) { // 2-byte tag
        if((i + 1) >= len) return false;
        if((buff[i + 1] & 0x80) != 0) return false; // 3+ byte tags unsupported
        tag = ((uint16_t)first_byte << 8) | buff[i + 1];
        i += 2;
        FURI_LOG_T(TAG, " 2-byte TLV EMV tag: %x", tag);
    } else {
        tag = first_byte;
        i += 1;
        FURI_LOG_T(TAG, " 1-byte TLV EMV tag: %x", tag);
    }

    if(i >= len) return false;
    uint8_t len_byte = buff[i++];
    if((len_byte & 0x80) != 0) { // long length value
        if(len_byte != 0x81) return false; // reject indefinite and >1-byte lengths
        if(i >= len) return false;
        tlen = buff[i++];
        FURI_LOG_T(TAG, " 2-byte TLV length: %zu", tlen);
    } else {
        tlen = len_byte;
        FURI_LOG_T(TAG, " 1-byte TLV length: %zu", tlen);
    }

    *off = i;
    *t = tag;
    *tl = tlen;
    return true;
}

static bool emv_decode_tl(
    const uint8_t* buff,
    size_t len,
    const uint8_t* fmt,
    size_t fmt_len,
    EmvApplication* app) {
    size_t i = 0;
    size_t f = 0;
    uint16_t tag = 0;
    size_t tlen = 0;

    if(len == 0 || emv_response_error(buff, len)) return false;

    while(f < fmt_len && i < len) {
        if(!emv_parse_tag(fmt, fmt_len, &tag, &tlen, &f)) return false;
        // The format comes from the card: never read past the record it describes
        if(tlen > len - i) return false;
        if(!emv_decode_tlv_tag(&buff[i], tag, tlen, app)) return false;
        i += tlen;
    }
    return true;
}

static bool emv_decode_response_tlv_depth(
    const uint8_t* buff,
    size_t len,
    EmvApplication* app,
    size_t depth) {
    if(depth >= EMV_TLV_MAX_DEPTH) return false;
    if(depth == 0) {
        if(len == 0 || emv_response_error(buff, len)) return false;
    }

    size_t i = 0;
    uint16_t tag = 0;
    size_t tlen = 0;

    while(i < len) {
        if((depth == 0) && ((len - i) == 2) && (buff[i] == 0x90) && (buff[i + 1] == 0x00)) {
            break;
        }

        uint8_t first_byte = buff[i];

        if(!emv_parse_tag(buff, len, &tag, &tlen, &i)) return false;
        if(tlen > len - i) return false;

        if((first_byte & 0x20) == 0x20) { // "Constructed" -- contains more TLV data to parse
            FURI_LOG_T(TAG, "Constructed TLV %x", tag);
            if(!emv_decode_response_tlv_depth(&buff[i], tlen, app, depth + 1)) {
                FURI_LOG_T(TAG, "Failed to decode response for %x", tag);
                return false;
            }
        } else {
            if(!emv_decode_tlv_tag(&buff[i], tag, tlen, app)) return false;
        }
        i += tlen;
    }
    return true;
}

static bool emv_decode_response_tlv(const uint8_t* buff, size_t len, EmvApplication* app) {
    return emv_decode_response_tlv_depth(buff, len, app, 0);
}

static bool emv_prepare_pdol(APDU* dest, const APDU* src) {
    uint16_t tag = 0;
    size_t tlen = 0;
    size_t i = 0;
    size_t src_size = MIN((size_t)src->size, sizeof(src->data));

    while(i < src_size) {
        bool tag_found = false;
        if(!emv_parse_tag(src->data, src_size, &tag, &tlen, &i)) {
            FURI_LOG_T(TAG, "Parsing PDOL failed at 0x%zx", i);
            dest->size = 0;
            return false;
        }

        if(tlen > sizeof(dest->data) - dest->size) {
            dest->size = 0;
            return false;
        }

        for(size_t j = 0; j < COUNT_OF(pdol_values); j++) {
            if(tag == pdol_values[j].tag) {
                // The card may ask for more bytes than we have: pad the rest with zeros
                size_t known = MIN(tlen, (size_t)pdol_values[j].len);
                if(known > 0) memcpy(dest->data + dest->size, pdol_values[j].data, known);
                if(tlen > known) memset(dest->data + dest->size + known, 0, tlen - known);
                dest->size += tlen;
                tag_found = true;
                break;
            }
        }

        if(!tag_found) {
            // Unknown tag, fill zeros
            if(tlen > 0) memset(dest->data + dest->size, 0, tlen);
            dest->size += tlen;
        }
    }
    return true;
}

EmvError emv_poller_select_ppse(EmvPoller* instance) {
    EmvError error = EmvErrorNone;

    const uint8_t emv_select_ppse_cmd[] = {
        0x00, 0xA4, // SELECT ppse
        0x04, 0x00, // P1:By name, P2: empty
        0x0e, // Lc: Data length
        0x32, 0x50, 0x41, 0x59, 0x2e, 0x53, 0x59, // Data string:
        0x53, 0x2e, 0x44, 0x44, 0x46, 0x30, 0x31, // 2PAY.SYS.DDF01 (PPSE)
        0x00 // Le
    };

    bit_buffer_reset(instance->tx_buffer);
    bit_buffer_reset(instance->rx_buffer);

    bit_buffer_copy_bytes(instance->tx_buffer, emv_select_ppse_cmd, sizeof(emv_select_ppse_cmd));
    do {
        FURI_LOG_D(TAG, "Send select PPSE");

        Iso14443_4aError iso14443_4a_error = iso14443_4a_poller_send_block_pwt_ext(
            instance->iso14443_4a_poller, instance->tx_buffer, instance->rx_buffer);

        if(iso14443_4a_error != Iso14443_4aErrorNone) {
            FURI_LOG_E(TAG, "Failed select PPSE");
            error = emv_process_error(iso14443_4a_error);
            break;
        }

        emv_trace(instance, "Select PPSE answer:");

        const uint8_t* buff = bit_buffer_get_data(instance->rx_buffer);

        if(!emv_decode_response_tlv(
               buff,
               bit_buffer_get_size_bytes(instance->rx_buffer),
               &instance->data->emv_application)) {
            error = EmvErrorProtocol;
            FURI_LOG_E(TAG, "Failed to parse application");
        }
    } while(false);

    return error;
}

EmvError emv_poller_select_application(EmvPoller* instance) {
    EmvError error = EmvErrorNone;

    const uint8_t emv_select_header[] = {
        0x00,
        0xA4, // SELECT application
        0x04,
        0x00 // P1:By name, P2:First or only occurence
    };

    bit_buffer_reset(instance->tx_buffer);
    bit_buffer_reset(instance->rx_buffer);

    // Copy header
    bit_buffer_copy_bytes(instance->tx_buffer, emv_select_header, sizeof(emv_select_header));

    if(instance->data->emv_application.aid_len > sizeof(instance->data->emv_application.aid)) {
        return EmvErrorProtocol;
    }

    // Copy AID
    bit_buffer_append_byte(instance->tx_buffer, instance->data->emv_application.aid_len);
    bit_buffer_append_bytes(
        instance->tx_buffer,
        instance->data->emv_application.aid,
        instance->data->emv_application.aid_len);
    bit_buffer_append_byte(instance->tx_buffer, 0x00);

    do {
        FURI_LOG_D(TAG, "Start application");

        Iso14443_4aError iso14443_4a_error = iso14443_4a_poller_send_block_pwt_ext(
            instance->iso14443_4a_poller, instance->tx_buffer, instance->rx_buffer);

        emv_trace(instance, "Start application answer:");

        if(iso14443_4a_error != Iso14443_4aErrorNone) {
            FURI_LOG_E(TAG, "Failed to read PAN or PDOL");
            error = emv_process_error(iso14443_4a_error);
            break;
        }

        const uint8_t* buff = bit_buffer_get_data(instance->rx_buffer);

        if(!emv_decode_response_tlv(
               buff,
               bit_buffer_get_size_bytes(instance->rx_buffer),
               &instance->data->emv_application)) {
            error = EmvErrorProtocol;
            FURI_LOG_E(TAG, "Failed to parse application");
            break;
        }

    } while(false);

    return error;
}

EmvError emv_poller_get_processing_options(EmvPoller* instance) {
    EmvError error = EmvErrorNone;

    const uint8_t emv_gpo_header[] = {0x80, 0xA8, 0x00, 0x00};

    bit_buffer_reset(instance->tx_buffer);
    bit_buffer_reset(instance->rx_buffer);

    // Copy header
    bit_buffer_copy_bytes(instance->tx_buffer, emv_gpo_header, sizeof(emv_gpo_header));

    // Prepare and copy pdol parameters
    APDU pdol_data = {0, {0}};
    if(!emv_prepare_pdol(&pdol_data, &instance->data->emv_application.pdol) ||
       pdol_data.size > (MAX_APDU_LEN - 2)) {
        return EmvErrorProtocol;
    }

    bit_buffer_append_byte(instance->tx_buffer, 0x02 + pdol_data.size);
    bit_buffer_append_byte(instance->tx_buffer, 0x83);
    bit_buffer_append_byte(instance->tx_buffer, pdol_data.size);

    bit_buffer_append_bytes(instance->tx_buffer, pdol_data.data, pdol_data.size);
    bit_buffer_append_byte(instance->tx_buffer, 0x00);

    do {
        FURI_LOG_D(TAG, "Get proccessing options");

        Iso14443_4aError iso14443_4a_error = iso14443_4a_poller_send_block_pwt_ext(
            instance->iso14443_4a_poller, instance->tx_buffer, instance->rx_buffer);

        emv_trace(instance, "Get processing options answer:");

        if(iso14443_4a_error != Iso14443_4aErrorNone) {
            FURI_LOG_E(TAG, "Failed to get processing options, error %u", iso14443_4a_error);
            error = emv_process_error(iso14443_4a_error);
            break;
        }

        const uint8_t* buff = bit_buffer_get_data(instance->rx_buffer);

        if(!emv_decode_response_tlv(
               buff,
               bit_buffer_get_size_bytes(instance->rx_buffer),
               &instance->data->emv_application)) {
            error = EmvErrorProtocol;
            FURI_LOG_E(TAG, "Failed to parse processing options");
        }
    } while(false);

    return error;
}

EmvError emv_poller_read_sfi_record(EmvPoller* instance, uint8_t sfi, uint8_t record_num) {
    EmvError error = EmvErrorNone;
    FuriString* text = furi_string_alloc();

    uint8_t sfi_param = (sfi << 3) | (1 << 2);
    uint8_t emv_sfi_header[] = {
        0x00,
        0xB2, // READ RECORD
        record_num, // P1:record_number
        sfi_param, // P2:SFI
        0x00 // Le
    };

    bit_buffer_reset(instance->tx_buffer);
    bit_buffer_reset(instance->rx_buffer);

    bit_buffer_copy_bytes(instance->tx_buffer, emv_sfi_header, sizeof(emv_sfi_header));

    do {
        Iso14443_4aError iso14443_4a_error = iso14443_4a_poller_send_block_pwt_ext(
            instance->iso14443_4a_poller, instance->tx_buffer, instance->rx_buffer);

        furi_string_printf(text, "SFI 0x%X record %d:", sfi, record_num);
        emv_trace(instance, furi_string_get_cstr(text));

        if(iso14443_4a_error != Iso14443_4aErrorNone) {
            FURI_LOG_E(TAG, "Failed to read SFI 0x%X record %d", sfi, record_num);
            error = emv_process_error(iso14443_4a_error);
            break;
        }
    } while(false);

    furi_string_free(text);

    return error;
}

EmvError emv_poller_read_afl(EmvPoller* instance, bool bruteforce_sfi, uint16_t* readed_mask) {
    EmvError error = EmvErrorNone;
    bool pan_fetched = (instance->data->emv_application.pan_len);
    bool cardholder_name_fetched = strlen(instance->data->emv_application.cardholder_name);

    if(!bruteforce_sfi) {
        // SEARCH PAN, RETURN WHEN FOUND
        APDU* afl = &instance->data->emv_application.afl;

        if(afl->size == 0) {
            return false;
        }

        FURI_LOG_D(TAG, "Search PAN in SFI");

        // Iterate through all files
        for(size_t i = 0; i + 3 < afl->size; i += 4) {
            uint8_t sfi = afl->data[i] >> 3;
            uint8_t record_start = afl->data[i + 1];
            uint8_t record_end = afl->data[i + 2];
            // Iterate through all records in file
            for(uint16_t record = record_start; record <= record_end; ++record) {
                if((sfi >= 2) && (sfi <= 3) && (record <= 5))
                    FURI_BIT_SET(
                        *readed_mask,
                        record + ((sfi - 2) * 8)); //black magic: mask 0003333300022222

                error = emv_poller_read_sfi_record(instance, sfi, record);
                if(error != EmvErrorNone) break;

                if(!emv_decode_response_tlv(
                       bit_buffer_get_data(instance->rx_buffer),
                       bit_buffer_get_size_bytes(instance->rx_buffer),
                       &instance->data->emv_application)) {
                    error = EmvErrorProtocol;
                    FURI_LOG_T(TAG, "Failed to parse SFI 0x%X record %d", sfi, record);
                }

                if(instance->data->emv_application.pan_len) {
                    pan_fetched = true;
                    break;
                } // Card number fetched
            }
            if(pan_fetched) break;
        }
    } else { // BRUTFORCE FILES 2-3. SEARCH CARDHOLDER NAME
        FURI_LOG_T(TAG, "Bruteforce files 2-3");
        for(size_t sfi = 2; sfi <= 3; sfi++) {
            // Iterate through records 1-5 in file
            for(size_t record = 1; record <= 5; record++) {
                // Skip previously readed sfi
                if((*readed_mask >> (record + ((sfi - 2) * 8))) & (0b1)) continue;

                error = emv_poller_read_sfi_record(instance, sfi, record);
                if(error != EmvErrorNone) break;

                if(!emv_decode_response_tlv(
                       bit_buffer_get_data(instance->rx_buffer),
                       bit_buffer_get_size_bytes(instance->rx_buffer),
                       &instance->data->emv_application)) {
                    error = EmvErrorProtocol;
                    FURI_LOG_T(TAG, "Failed to parse SFI 0x%X record %d", sfi, record);
                }

                if(strlen(instance->data->emv_application.cardholder_name))
                    cardholder_name_fetched = true;
            }
        }
    }

    if((pan_fetched && (!bruteforce_sfi)) || (cardholder_name_fetched && bruteforce_sfi))
        return EmvErrorNone;
    else
        return error;
}

static EmvError emv_poller_req_get_data(EmvPoller* instance, uint16_t tag) {
    EmvError error = EmvErrorNone;

    bit_buffer_reset(instance->tx_buffer);
    bit_buffer_reset(instance->rx_buffer);

    bit_buffer_append_byte(instance->tx_buffer, EMV_REQ_GET_DATA >> 8);
    bit_buffer_append_byte(instance->tx_buffer, EMV_REQ_GET_DATA & 0xFF);
    bit_buffer_append_byte(instance->tx_buffer, tag >> 8);
    bit_buffer_append_byte(instance->tx_buffer, tag & 0xFF);
    bit_buffer_append_byte(instance->tx_buffer, 0x00); //Length

    do {
        FURI_LOG_D(TAG, "Get data for tag 0x%x", tag);

        Iso14443_4aError iso14443_4a_error = iso14443_4a_poller_send_block_pwt_ext(
            instance->iso14443_4a_poller, instance->tx_buffer, instance->rx_buffer);

        emv_trace(instance, "Get log data answer:");

        if(iso14443_4a_error != Iso14443_4aErrorNone) {
            FURI_LOG_E(TAG, "Failed to get data, error %u", iso14443_4a_error);
            error = emv_process_error(iso14443_4a_error);
            break;
        }

        const uint8_t* buff = bit_buffer_get_data(instance->rx_buffer);

        if(!emv_decode_response_tlv(
               buff,
               bit_buffer_get_size_bytes(instance->rx_buffer),
               &instance->data->emv_application)) {
            error = EmvErrorProtocol;
            FURI_LOG_E(TAG, "Failed to parse get data");
        }
    } while(false);

    return error;
}

EmvError emv_poller_get_pin_try_counter(EmvPoller* instance) {
    return emv_poller_req_get_data(instance, EMV_TAG_PIN_TRY_COUNTER);
}

EmvError emv_poller_get_last_online_atc(EmvPoller* instance) {
    return emv_poller_req_get_data(instance, EMV_TAG_LAST_ONLINE_ATC);
}

static EmvError emv_poller_get_log_format(EmvPoller* instance) {
    return emv_poller_req_get_data(instance, EMV_TAG_LOG_FMT);
}

EmvError emv_poller_read_log_entry(EmvPoller* instance) {
    EmvError error = EmvErrorProtocol;

    if(!instance->data->emv_application.log_sfi) return error;
    uint8_t records = instance->data->emv_application.log_records;
    if(records == 0) {
        return error;
    }

    instance->data->emv_application.saving_trans_list = true;
    error = emv_poller_get_log_format(instance);
    if(error != EmvErrorNone) return error;

    FURI_LOG_D(TAG, "Read Transaction logs");

    uint8_t sfi = instance->data->emv_application.log_sfi;
    uint8_t record_start = 1;
    uint8_t record_end = records;
    // Iterate through all records in file
    for(uint16_t record = record_start; record <= record_end; ++record) {
        if(instance->data->emv_application.active_tr >=
           COUNT_OF(instance->data->emv_application.trans)) {
            break;
        }
        error = emv_poller_read_sfi_record(instance, sfi, record);
        if(error != EmvErrorNone) break;
        if(!emv_decode_tl(
               bit_buffer_get_data(instance->rx_buffer),
               bit_buffer_get_size_bytes(instance->rx_buffer),
               instance->data->emv_application.log_fmt,
               instance->data->emv_application.log_fmt_len,
               &instance->data->emv_application)) {
            error = EmvErrorProtocol;
            FURI_LOG_T(TAG, "Failed to parse log SFI 0x%X record %d", sfi, record);
            break;
        }

        instance->data->emv_application.active_tr++;
    }

    instance->data->emv_application.saving_trans_list = false;
    return error;
}
