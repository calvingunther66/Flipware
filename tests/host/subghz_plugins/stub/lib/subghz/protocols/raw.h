#pragma once
#include <furi.h>

typedef struct SubGhzProtocolEncoderRAW SubGhzProtocolEncoderRAW;
typedef void (*SubGhzProtocolEncoderRAWCallbackEnd)(void* context);

void subghz_protocol_raw_file_encoder_worker_set_callback_end(
    SubGhzProtocolEncoderRAW* instance,
    SubGhzProtocolEncoderRAWCallbackEnd callback,
    void* context);
