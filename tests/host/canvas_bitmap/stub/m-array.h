#pragma once

#include <stddef.h>

#define M_POD_OPLIST
#define ARRAY_OPLIST(name, oplist)
#define ARRAY_DEF(name, type, ...)                             \
    typedef struct {                                           \
        type* data;                                            \
        size_t size;                                           \
    } name##_t;                                                \
    static inline void name##_init(name##_t a) {               \
        (void)a;                                               \
    }                                                          \
    static inline void name##_clear(name##_t a) {              \
        (void)a;                                               \
    }                                                          \
    static inline size_t name##_count(name##_t a, type v) {    \
        (void)a;                                               \
        (void)v;                                               \
        return 0;                                              \
    }                                                          \
    static inline void name##_push_back(name##_t a, type v) {  \
        (void)a;                                               \
        (void)v;                                               \
    }                                                          \
    static inline void name##_remove_val(name##_t a, type v) { \
        (void)a;                                               \
        (void)v;                                               \
    }

#define M_EACH(p, arr, type) (CanvasCallbackPair* p = NULL; p != NULL; p++)
