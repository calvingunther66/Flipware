#pragma once
/* Minimal uzlib.h stub so lib/toolbox/compress.c compiles on the host without lib/uzlib. */

#include <stdint.h>

#define TINF_OK (0)

struct uzlib_uncomp {
    const uint8_t* source;
    const uint8_t* source_limit;
    int (*source_read_cb)(struct uzlib_uncomp* uncomp);
    uint8_t* dest;
    uint8_t* dest_limit;
};

static inline void
    uzlib_uncompress_init(struct uzlib_uncomp* d, void* dict, unsigned int dict_len) {
    (void)d;
    (void)dict;
    (void)dict_len;
}

static inline int uzlib_gzip_parse_header(struct uzlib_uncomp* d) {
    (void)d;
    return -1;
}

static inline int uzlib_uncompress_chksum(struct uzlib_uncomp* d) {
    (void)d;
    return -1;
}
