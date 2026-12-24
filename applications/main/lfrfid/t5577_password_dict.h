#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <storage/storage.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LFRFID_T5577_DICT_ASSETS_DIR  EXT_PATH("lfrfid/assets")
#define LFRFID_T5577_DICT_SYSTEM_PATH EXT_PATH("lfrfid/assets/t5577_dict.lfrfid")
#define LFRFID_T5577_DICT_USER_PATH   EXT_PATH("lfrfid/assets/t5577_dict_user.lfrfid")
#define LFRFID_T5577_PASSWORD_SIZE    4U

typedef enum {
    T5577PasswordDictAddOK,
    T5577PasswordDictAddDuplicate,
    T5577PasswordDictAddError,
} T5577PasswordDictAddResult;

typedef struct T5577PasswordIter T5577PasswordIter;

/** Get the compiled-in fallback T5577 password list (used when SD card is absent). */
const uint32_t* t5577_password_dict_get_fallback(uint8_t* len);

/** Allocate an iterator over custom_pass -> user dictionary -> system dictionary (or fallback).
 *  Passing NULL for user_path or system_path uses the default SD card paths.
 */
T5577PasswordIter* t5577_password_iter_alloc(
    uint32_t custom_pass,
    bool include_custom,
    const char* user_path,
    const char* system_path);

/** Free password iterator and any open dictionary handles. */
void t5577_password_iter_free(T5577PasswordIter* iter);

/** Total candidate passwords across custom + user + system (or fallback). */
uint32_t t5577_password_iter_total(const T5577PasswordIter* iter);

/** Fetch the next candidate 32-bit password. Returns false when exhausted. */
bool t5577_password_iter_next(T5577PasswordIter* iter, uint32_t* out_pass, bool* is_custom);

typedef struct {
    size_t added;
    size_t duplicates;
    size_t errors;
} T5577PasswordDictBatchResult;

/** Append a unique 32-bit password to the user dictionary file at path (or default SD user path). */
T5577PasswordDictAddResult t5577_password_dict_add_user(uint32_t password, const char* user_path);

/** Append a batch of 32-bit passwords to the user dictionary file at path (or default SD user path),
 *  ensuring directories once, opening KeysDict once, deduplicating against existing entries in one
 *  pass, and appending all non-duplicate passwords before closing.
 */
bool t5577_password_dict_add_user_batch(
    const uint32_t* passwords,
    size_t count,
    const char* user_path,
    T5577PasswordDictBatchResult* out);

#ifdef __cplusplus
}
#endif
