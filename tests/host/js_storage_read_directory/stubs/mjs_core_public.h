#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct mjs;
typedef uint64_t mjs_val_t;

typedef enum {
    MJS_OK = 0,
    MJS_BAD_ARGS_ERROR,
    MJS_INTERNAL_ERROR,
} mjs_err_t;

#define MJS_UNDEFINED            ((mjs_val_t)0)
#define MJS_DESTRUCTOR_PROP_NAME "__d"
#define MJS_MK_FN(fn)            mjs_mk_foreign(mjs, (void*)(uintptr_t)(fn))

void mjs_return(struct mjs* mjs, mjs_val_t v);
mjs_err_t mjs_prepend_errorf(struct mjs* mjs, mjs_err_t err, const char* fmt, ...);

mjs_val_t mjs_mk_boolean(struct mjs* mjs, bool v);
mjs_val_t mjs_mk_number(struct mjs* mjs, double v);
mjs_val_t mjs_mk_string(struct mjs* mjs, const char* str, size_t len, bool copy);
mjs_val_t mjs_mk_array_buf(struct mjs* mjs, char* buf, size_t len);
mjs_val_t mjs_mk_object(struct mjs* mjs);
mjs_val_t mjs_mk_array(struct mjs* mjs);
mjs_val_t mjs_mk_foreign(struct mjs* mjs, void* ptr);

mjs_err_t mjs_array_push(struct mjs* mjs, mjs_val_t arr, mjs_val_t v);

bool mjs_is_string(mjs_val_t v);
bool mjs_is_array_buf(mjs_val_t v);
const char* mjs_get_string(struct mjs* mjs, mjs_val_t* v, size_t* len);
char* mjs_array_buf_get_ptr(struct mjs* mjs, mjs_val_t v, size_t* len);

mjs_val_t mjs_get_this(struct mjs* mjs);
mjs_val_t mjs_get(struct mjs* mjs, mjs_val_t obj, const char* name, size_t name_len);
mjs_err_t mjs_set(struct mjs* mjs, mjs_val_t obj, const char* name, size_t name_len, mjs_val_t v);
int mjs_del(struct mjs* mjs, mjs_val_t obj, const char* name, size_t name_len);
void* mjs_get_ptr(struct mjs* mjs, mjs_val_t v);
