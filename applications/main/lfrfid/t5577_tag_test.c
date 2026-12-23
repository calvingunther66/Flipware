#include "t5577_tag_test.h"
#include "t5577_password_dict.h"

#include <bit_lib.h>
#include <lib/lfrfid/tools/t5577.h>
#include <toolbox/keys_dict.h>
#include <string.h>

static bool t5577_probe_is_running(const volatile bool* running) {
    return !running || *running;
}

static bool t5577_probe_try_password(uint32_t pass, T5577ProbeInfo* info) {
    uint32_t block0 = 0;
    if(t5577_read_block(0, 0, true, pass, &block0)) {
        info->result = T5577ProbeResultPasswordProtected;
        info->block0 = block0;
        info->has_block0 = true;
        info->password = pass;
        info->password_known = true;
        return true;
    }
    return false;
}

void t5577_probe_tag(
    const volatile bool* running,
    uint32_t custom_pass,
    const char* user_dict_path,
    T5577ProbeInfo* info) {
    if(!info) return;
    memset(info, 0, sizeof(*info));
    info->result = T5577ProbeResultNotT5577;

    if(!t5577_probe_is_running(running)) {
        info->result = T5577ProbeResultCancelled;
        return;
    }

    // 1. Direct read of Page 0 Block 0 without password
    uint32_t block0 = 0;
    if(t5577_read_block(0, 0, false, 0, &block0)) {
        info->block0 = block0;
        info->has_block0 = true;
        if(block0 & LFRFID_T5577_PWD) {
            info->result = T5577ProbeResultPasswordProtected;
        } else {
            info->result = T5577ProbeResultUnprotected;
        }
        return;
    }

    if(!t5577_probe_is_running(running)) {
        info->result = T5577ProbeResultCancelled;
        return;
    }

    // 2. Direct read of Page 1 Block 0 without password (some tags allow Page 1 read with PWD=1)
    uint32_t page1_b0 = 0;
    if(t5577_read_block(1, 0, false, 0, &page1_b0)) {
        info->result = T5577ProbeResultPasswordProtected;
        return;
    }

    if(!t5577_probe_is_running(running)) {
        info->result = T5577ProbeResultCancelled;
        return;
    }

    // 3. Try common factory password 0x00000000
    if(t5577_probe_try_password(0x00000000U, info)) {
        return;
    }

    if(!t5577_probe_is_running(running)) {
        info->result = T5577ProbeResultCancelled;
        return;
    }

    // 4. Try custom password if non-zero
    if(custom_pass != 0x00000000U && t5577_probe_try_password(custom_pass, info)) {
        return;
    }

    // 5. Try user dictionary passwords (e.g. sniffed or user-added passwords)
    const char* u_path = user_dict_path ? user_dict_path : LFRFID_T5577_DICT_USER_PATH;
    if(keys_dict_check_presence(u_path)) {
        KeysDict* dict =
            keys_dict_alloc(u_path, KeysDictModeOpenExisting, LFRFID_T5577_PASSWORD_SIZE);
        if(dict) {
            uint8_t key[LFRFID_T5577_PASSWORD_SIZE];
            while(t5577_probe_is_running(running) &&
                  keys_dict_get_next_key(dict, key, sizeof(key))) {
                uint32_t pass = (uint32_t)bit_lib_bytes_to_num_be(key, sizeof(key));
                if(pass == 0x00000000U || pass == custom_pass) continue;
                if(t5577_probe_try_password(pass, info)) {
                    keys_dict_free(dict);
                    return;
                }
            }
            keys_dict_free(dict);
        }
    }

    if(!t5577_probe_is_running(running)) {
        info->result = T5577ProbeResultCancelled;
    }
}
