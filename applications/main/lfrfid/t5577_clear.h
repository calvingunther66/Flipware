#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    T5577ClearResultSuccess,
    T5577ClearResultAlreadyClear,
    T5577ClearResultFailed,
    T5577ClearResultCancelled,
} T5577ClearResult;

typedef void (
    *T5577ClearProgressCallback)(uint32_t current, uint32_t total, bool is_custom, void* context);

typedef struct {
    T5577ClearResult result;
    uint32_t matched_password;
    uint32_t attempts;
} T5577ClearInfo;

/** Attempt to clear a T5577 tag's password and reset its config to standard EM4100 (PWD=0).
 *  Verifies via t5577_read_block(0, 0, false, 0, ...) and stops immediately on first verified clear.
 *
 *  @param running          Cancellable flag; stops promptly when false
 *  @param custom_pass      Custom password entered by user
 *  @param user_dict_path   User dictionary path (NULL = default SD path)
 *  @param system_dict_path System dictionary path (NULL = default SD path)
 *  @param progress_cb      Optional progress callback invoked before each candidate
 *  @param progress_ctx     Context passed to progress_cb
 *  @param[out] info        Optional output details
 */
T5577ClearResult t5577_clear_password_run(
    const volatile bool* running,
    uint32_t custom_pass,
    const char* user_dict_path,
    const char* system_dict_path,
    T5577ClearProgressCallback progress_cb,
    void* progress_ctx,
    T5577ClearInfo* info);

#ifdef __cplusplus
}
#endif
