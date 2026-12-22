#include "t5577_clear.h"
#include "t5577_password_dict.h"

#include <furi.h>
#include <furi_hal_rfid.h>
#include <lib/lfrfid/tools/t5577.h>
#include <string.h>

// Standard EM4100 T5577 config (RF/64, Manchester, MAXBLK=2, PWD=0)
#define T5577_CLEAR_DEFAULT_BLOCK0 0x00148040U

static bool t5577_clear_is_running(const volatile bool* running) {
    return !running || *running;
}

static bool t5577_clear_verify_unprotected(void) {
    uint32_t block0 = 0;
    if(!t5577_read_block(0, 0, false, 0, &block0)) {
        return false;
    }
    return (block0 & LFRFID_T5577_PWD) == 0U;
}

T5577ClearResult t5577_clear_password_run(
    const volatile bool* running,
    uint32_t custom_pass,
    const char* user_dict_path,
    const char* system_dict_path,
    T5577ClearProgressCallback progress_cb,
    void* progress_ctx,
    T5577ClearInfo* info) {
    T5577ClearInfo local_info = {.result = T5577ClearResultFailed};

    if(!t5577_clear_is_running(running)) {
        local_info.result = T5577ClearResultCancelled;
        if(info) *info = local_info;
        return local_info.result;
    }

    LFRFIDT5577 clear_b0 = {
        .block[0] = T5577_CLEAR_DEFAULT_BLOCK0,
        .mask = 0x01U,
    };
    LFRFIDT5577 clear_b7 = {
        .block[7] = 0,
        .mask = 0x80U,
    };

    // If the tag is already readable without a password, do not blast password-mode frames.
    if(t5577_clear_verify_unprotected()) {
        LFRFIDT5577 clear_both = {
            .block[0] = T5577_CLEAR_DEFAULT_BLOCK0,
            .block[7] = 0,
            .mask = 0x81U,
        };
        t5577_write_with_mask(&clear_both, 0, false, 0);
        furi_delay_ms(8);
        if(t5577_clear_verify_unprotected()) {
            local_info.result = T5577ClearResultAlreadyClear;
            if(info) *info = local_info;
            return local_info.result;
        }
    }

    T5577PasswordIter* iter =
        t5577_password_iter_alloc(custom_pass, true, user_dict_path, system_dict_path);
    if(!iter) {
        if(info) *info = local_info;
        return local_info.result;
    }

    uint32_t total = t5577_password_iter_total(iter);
    uint32_t current = 0;
    uint32_t candidate = 0;
    bool is_custom = false;

    while(t5577_clear_is_running(running) &&
          t5577_password_iter_next(iter, &candidate, &is_custom)) {
        current++;
        if(!is_custom && candidate == custom_pass) {
            continue;
        }

        if(progress_cb) {
            progress_cb(current, total, is_custom, progress_ctx);
        }

        local_info.attempts++;
        // Clear PWD=0 in block 0 first while candidate password is still active in block 7.
        t5577_write_with_mask(&clear_b0, 0, true, candidate);
        furi_delay_ms(8);

        if(!t5577_clear_is_running(running)) {
            break;
        }

        if(t5577_clear_verify_unprotected()) {
            // Tag is now confirmed unprotected; zero block 7 with an unauthenticated write.
            t5577_write_with_mask(&clear_b7, 0, false, 0);
            furi_delay_ms(8);
            local_info.result = T5577ClearResultSuccess;
            local_info.matched_password = candidate;
            break;
        }
    }

    t5577_password_iter_free(iter);

    if(local_info.result == T5577ClearResultFailed && !t5577_clear_is_running(running)) {
        local_info.result = T5577ClearResultCancelled;
    }

    if(info) *info = local_info;
    return local_info.result;
}
