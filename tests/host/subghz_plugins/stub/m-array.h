#pragma once
#define ARRAY_DEF(name, type, ...) \
    typedef struct {               \
        int dummy;                 \
    } name##_t;
#define ARRAY_OPLIST(...)
