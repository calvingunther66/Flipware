#include "t5577_password_dict.h"

#include <bit_lib.h>
#include <furi.h>
#include <toolbox/keys_dict.h>
#include <stdlib.h>
#include <string.h>

static const uint32_t t5577_fallback_passwords[] = {
    0x00000000, 0x00000001, 0x00000002, 0x0000000A, 0x0000000B, 0x00012323, 0x000D8787, 0x00434343,
    0x01010101, 0x01020304, 0x01234567, 0x02030405, 0x03040506, 0x04050607, 0x05060708, 0x05D73B9F,
    0x06070809, 0x0708090A, 0x07CEE75D, 0x07D7BB0B, 0x08090A0B, 0x090A0B0C, 0x0A0B0C0D, 0x0B0C0D0E,
    0x0C0D0E0F, 0x0CB7E7FC, 0x10000000, 0x10041004, 0x10101010, 0x11111111, 0x11112222, 0x11223344,
    0x12121212, 0x121AD038, 0x12341234, 0x12344321, 0x12345678, 0x1234ABCD, 0x126C248A, 0x13131313,
    0x19721972, 0x19920427, 0x1C0B5848, 0x20000000, 0x20002000, 0x20206666, 0x22222222, 0x22334455,
    0x27182818, 0x30000000, 0x31415926, 0x314159E0, 0x33333333, 0x33445566, 0x40000000, 0x44444444,
    0x444E4752, 0x44556677, 0x44B44CAE, 0x4E457854, 0x4F271149, 0x50000000, 0x50415353, 0x50520901,
    0x50524F58, 0x51243648, 0x5469616E, 0x55555555, 0x55667788, 0x55AA55AA, 0x575F4F4B, 0x57721566,
    0x60000000, 0x65857569, 0x66666666, 0x66778899, 0x69314718, 0x69696969, 0x70000000, 0x7686962A,
    0x77777777, 0x778899AA, 0x7854794A, 0x80000000, 0x87654321, 0x88661858, 0x88888888, 0x8899AABB,
    0x89A69E60, 0x90000000, 0x932D9963, 0x93C467E3, 0x9636EF8F, 0x99999999, 0x99AABBCC, 0x9E3779B9,
    0xA0000000, 0xA0A1A2A3, 0xA5B4C3D2, 0xAA55AA55, 0xAA55BBBB, 0xAAAAAAAA, 0xAABBCCDD, 0xABCD1234,
    0xB0000000, 0xB0B1B2B3, 0xB5F44686, 0xBBBBBBBB, 0xBBCCDDEE, 0xC0000000, 0xC0F5009A, 0xC6EF3720,
    0xCCCCCCCC, 0xCCDDEEFF, 0xD0000000, 0xDDDDDDDD, 0xDEADC0DE, 0xE0000000, 0xE4204998, 0xE9920427,
    0xEEEEEEEE, 0xF0000000, 0xF1EA5EED, 0xF9DCEBA0, 0xFABADA11, 0xFEEDBEEF, 0xFFFFFFFF};

typedef enum {
    T5577IterStageCustom,
    T5577IterStageUserDict,
    T5577IterStageSystemDict,
    T5577IterStageFallback,
    T5577IterStageDone,
} T5577IterStage;

struct T5577PasswordIter {
    T5577IterStage stage;
    uint32_t custom_pass;
    bool include_custom;
    KeysDict* user_dict;
    KeysDict* system_dict;
    bool use_fallback;
    size_t fallback_index;
    uint32_t total;
};

const uint32_t* t5577_password_dict_get_fallback(uint8_t* len) {
    if(len) {
        *len = (uint8_t)(sizeof(t5577_fallback_passwords) / sizeof(t5577_fallback_passwords[0]));
    }
    return t5577_fallback_passwords;
}

T5577PasswordIter* t5577_password_iter_alloc(
    uint32_t custom_pass,
    bool include_custom,
    const char* user_path,
    const char* system_path) {
    T5577PasswordIter* iter = calloc(1, sizeof(T5577PasswordIter));
    if(!iter) return NULL;

    iter->custom_pass = custom_pass;
    iter->include_custom = include_custom;
    iter->stage = include_custom ? T5577IterStageCustom : T5577IterStageUserDict;

    if(include_custom) {
        iter->total += 1;
    }

    const char* u_path = user_path ? user_path : LFRFID_T5577_DICT_USER_PATH;
    const char* s_path = system_path ? system_path : LFRFID_T5577_DICT_SYSTEM_PATH;

    if(keys_dict_check_presence(u_path)) {
        iter->user_dict =
            keys_dict_alloc(u_path, KeysDictModeOpenExisting, LFRFID_T5577_PASSWORD_SIZE);
        if(iter->user_dict) {
            size_t count = keys_dict_get_total_keys(iter->user_dict);
            if(count > 0) {
                iter->total += (uint32_t)count;
            } else {
                keys_dict_free(iter->user_dict);
                iter->user_dict = NULL;
            }
        }
    }

    if(keys_dict_check_presence(s_path)) {
        iter->system_dict =
            keys_dict_alloc(s_path, KeysDictModeOpenExisting, LFRFID_T5577_PASSWORD_SIZE);
        if(iter->system_dict) {
            size_t count = keys_dict_get_total_keys(iter->system_dict);
            if(count > 0) {
                iter->total += (uint32_t)count;
            } else {
                keys_dict_free(iter->system_dict);
                iter->system_dict = NULL;
            }
        }
    }

    if(!iter->system_dict) {
        iter->use_fallback = true;
        iter->total +=
            (uint32_t)(sizeof(t5577_fallback_passwords) / sizeof(t5577_fallback_passwords[0]));
    }

    return iter;
}

void t5577_password_iter_free(T5577PasswordIter* iter) {
    if(!iter) return;
    if(iter->user_dict) keys_dict_free(iter->user_dict);
    if(iter->system_dict) keys_dict_free(iter->system_dict);
    free(iter);
}

uint32_t t5577_password_iter_total(const T5577PasswordIter* iter) {
    return iter ? iter->total : 0;
}

bool t5577_password_iter_next(T5577PasswordIter* iter, uint32_t* out_pass, bool* is_custom) {
    if(!iter || !out_pass) return false;
    if(is_custom) *is_custom = false;

    while(iter->stage != T5577IterStageDone) {
        switch(iter->stage) {
        case T5577IterStageCustom:
            iter->stage = T5577IterStageUserDict;
            if(iter->include_custom) {
                *out_pass = iter->custom_pass;
                if(is_custom) *is_custom = true;
                return true;
            }
            break;

        case T5577IterStageUserDict:
            if(iter->user_dict) {
                uint8_t key[LFRFID_T5577_PASSWORD_SIZE];
                if(keys_dict_get_next_key(iter->user_dict, key, sizeof(key))) {
                    *out_pass = (uint32_t)bit_lib_bytes_to_num_be(key, sizeof(key));
                    return true;
                }
            }
            iter->stage = iter->use_fallback ? T5577IterStageFallback : T5577IterStageSystemDict;
            break;

        case T5577IterStageSystemDict:
            if(iter->system_dict) {
                uint8_t key[LFRFID_T5577_PASSWORD_SIZE];
                if(keys_dict_get_next_key(iter->system_dict, key, sizeof(key))) {
                    *out_pass = (uint32_t)bit_lib_bytes_to_num_be(key, sizeof(key));
                    return true;
                }
            }
            iter->stage = T5577IterStageDone;
            break;

        case T5577IterStageFallback: {
            size_t count = sizeof(t5577_fallback_passwords) / sizeof(t5577_fallback_passwords[0]);
            if(iter->fallback_index < count) {
                *out_pass = t5577_fallback_passwords[iter->fallback_index++];
                return true;
            }
            iter->stage = T5577IterStageDone;
            break;
        }

        case T5577IterStageDone:
            break;
        }
    }

    return false;
}

bool t5577_password_dict_add_user_batch(
    const uint32_t* passwords,
    size_t count,
    const char* user_path,
    T5577PasswordDictBatchResult* out) {
    T5577PasswordDictBatchResult result = {0};

    if(count == 0) {
        if(out) *out = result;
        return true;
    }

    if(!passwords) {
        result.errors = count;
        if(out) *out = result;
        return false;
    }

    bool stack_dup[64];
    bool* is_dup = (count <= sizeof(stack_dup)) ? stack_dup : calloc(count, sizeof(bool));
    if(!is_dup) {
        result.errors = count;
        if(out) *out = result;
        return false;
    }
    if(is_dup == stack_dup) {
        memset(stack_dup, 0, count * sizeof(bool));
    }

    size_t remaining = 0;
    for(size_t i = 0; i < count; i++) {
        for(size_t j = 0; j < i; j++) {
            if(passwords[j] == passwords[i]) {
                is_dup[i] = true;
                result.duplicates++;
                break;
            }
        }
        if(!is_dup[i]) {
            remaining++;
        }
    }

    const char* path = user_path ? user_path : LFRFID_T5577_DICT_USER_PATH;

    if(!user_path) {
        Storage* storage = furi_record_open(RECORD_STORAGE);
        storage_simply_mkdir(storage, EXT_PATH("lfrfid"));
        storage_simply_mkdir(storage, LFRFID_T5577_DICT_ASSETS_DIR);
        furi_record_close(RECORD_STORAGE);
    }

    KeysDict* dict = keys_dict_alloc(path, KeysDictModeOpenAlways, LFRFID_T5577_PASSWORD_SIZE);
    if(!dict) {
        result.errors = remaining;
        if(is_dup != stack_dup) free(is_dup);
        if(out) *out = result;
        return false;
    }

    // Check duplicates by parsed 32-bit value in one pass so lowercase/uppercase entries match.
    uint8_t existing[LFRFID_T5577_PASSWORD_SIZE];
    keys_dict_rewind(dict);
    while(remaining > 0 && keys_dict_get_next_key(dict, existing, sizeof(existing))) {
        uint32_t existing_pass = (uint32_t)bit_lib_bytes_to_num_be(existing, sizeof(existing));
        for(size_t i = 0; i < count; i++) {
            if(!is_dup[i] && passwords[i] == existing_pass) {
                is_dup[i] = true;
                result.duplicates++;
                remaining--;
            }
        }
    }

    for(size_t i = 0; i < count; i++) {
        if(is_dup[i]) continue;
        uint8_t key[LFRFID_T5577_PASSWORD_SIZE];
        bit_lib_num_to_bytes_be(passwords[i], sizeof(key), key);
        if(keys_dict_add_key(dict, key, sizeof(key))) {
            result.added++;
        } else {
            result.errors++;
        }
    }

    keys_dict_free(dict);
    if(is_dup != stack_dup) free(is_dup);
    if(out) *out = result;

    return result.errors == 0;
}

T5577PasswordDictAddResult t5577_password_dict_add_user(uint32_t password, const char* user_path) {
    T5577PasswordDictBatchResult batch = {0};
    t5577_password_dict_add_user_batch(&password, 1, user_path, &batch);

    if(batch.errors > 0) {
        return T5577PasswordDictAddError;
    }
    if(batch.duplicates > 0) {
        return T5577PasswordDictAddDuplicate;
    }
    return T5577PasswordDictAddOK;
}
