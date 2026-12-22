#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    T5577ProbeResultUnprotected,
    T5577ProbeResultPasswordProtected,
    T5577ProbeResultNotT5577,
    T5577ProbeResultCancelled,
} T5577ProbeResult;

typedef struct {
    T5577ProbeResult result;
    uint32_t block0;
    bool has_block0;
    uint32_t password;
    bool password_known;
} T5577ProbeInfo;

/** Probe a 125 kHz tag via t5577_read_block to determine whether it is an
 *  unprotected T5577, a password-protected T5577, or an absent / non-T5577 tag.
 *
 *  @param running        Cancellable flag; probing stops promptly when false
 *  @param custom_pass    Optional custom password to test (0 is always tested)
 *  @param user_dict_path Optional path to user dictionary (NULL uses default SD path)
 *  @param[out] info      Probe result details
 */
void t5577_probe_tag(
    const volatile bool* running,
    uint32_t custom_pass,
    const char* user_dict_path,
    T5577ProbeInfo* info);

#ifdef __cplusplus
}
#endif
