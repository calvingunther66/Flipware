#pragma once

#include "infrared_signal.h"

#ifdef __cplusplus
extern "C" {
#endif

InfraredErrorCode infrared_signal_validate_body(FlipperFormat* ff, FuriString* scratch);

#ifdef __cplusplus
}
#endif
