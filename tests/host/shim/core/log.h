#pragma once
// Host shim: logging compiles away, so code under test can keep its FURI_LOG_* calls.
#define FURI_LOG_T(...)
#define FURI_LOG_D(...)
#define FURI_LOG_I(...)
#define FURI_LOG_W(...)
#define FURI_LOG_E(...)
#define FURI_LOG_RAW_T(...)

typedef enum {
    FuriLogLevelNone = 1,
    FuriLogLevelError = 2,
    FuriLogLevelWarn = 3,
    FuriLogLevelInfo = 4,
    FuriLogLevelDebug = 5,
    FuriLogLevelTrace = 6,
} FuriLogLevel;

static inline FuriLogLevel furi_log_get_level(void) {
    return FuriLogLevelNone;
}
