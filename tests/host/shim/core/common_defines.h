#pragma once
// Host shim: the helper macros of furi/core/common_defines.h that parsers and protocols use.
#include <stddef.h>
#ifndef UNUSED
#define UNUSED(x) (void)(x)
#endif
#ifndef COUNT_OF
#define COUNT_OF(x) (sizeof(x) / sizeof(x[0]))
#endif
#ifndef MIN
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#endif
#ifndef MAX
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#endif
#ifndef FURI_PACKED
#define FURI_PACKED __attribute__((packed))
#endif
#ifndef FURI_CRITICAL_ENTER
#define FURI_CRITICAL_ENTER() \
    do {                      \
    } while(0)
#endif
#ifndef FURI_CRITICAL_EXIT
#define FURI_CRITICAL_EXIT() \
    do {                     \
    } while(0)
#endif
#ifndef FURI_BIT
#define FURI_BIT(x, n) (((x) >> (n)) & 1)
#endif
#ifndef FURI_BIT_SET
#define FURI_BIT_SET(x, n) ((x) |= (1U << (n)))
#endif
#ifndef FURI_SWAP
#define FURI_SWAP(x, y)       \
    do {                      \
        __typeof__(x) _t = x; \
        x = y;                \
        y = _t;               \
    } while(0)
#endif
