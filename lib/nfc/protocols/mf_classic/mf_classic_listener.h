#pragma once

#include "mf_classic.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct MfClassicListener MfClassicListener;

typedef enum {
    MfClassicListenerPrngModeHard,
    MfClassicListenerPrngModeWeak,
    MfClassicListenerPrngModeStatic,
    MfClassicListenerPrngModeStaticEncrypted,

    MfClassicListenerPrngModeNum,
} MfClassicListenerPrngMode;

typedef enum {
    MfClassicListenerEventTypeAuthContextPartCollected,
    MfClassicListenerEventTypeAuthContextFullCollected,
} MfClassicListenerEventType;

typedef union {
    MfClassicAuthContext auth_context;
} MfClassicListenerEventData;

typedef struct {
    MfClassicListenerEventType type;
    MfClassicListenerEventData* data;
} MfClassicListenerEvent;

void mf_classic_listener_set_prng_mode(MfClassicListener* instance, MfClassicListenerPrngMode mode);

#ifdef __cplusplus
}
#endif
