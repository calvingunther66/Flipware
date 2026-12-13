#pragma once
#include <lib/subghz/environment.h>
#include <lib/subghz/protocols/base.h>

typedef struct SubGhzReceiver SubGhzReceiver;
typedef void (*SubGhzReceiverCallback)(
    SubGhzReceiver* receiver,
    SubGhzProtocolDecoderBase* decoder_base,
    void* context);

SubGhzReceiver* subghz_receiver_alloc_init(SubGhzEnvironment* environment);
void subghz_receiver_free(SubGhzReceiver* instance);
void subghz_receiver_reset(SubGhzReceiver* instance);
void subghz_receiver_decode(SubGhzReceiver* instance, bool level, uint32_t duration);
void subghz_receiver_set_filter(SubGhzReceiver* instance, SubGhzProtocolFlag filter);
void subghz_receiver_set_ignore_filter(SubGhzReceiver* instance, SubGhzProtocolFilter filter);
void subghz_receiver_set_rx_callback(
    SubGhzReceiver* instance,
    SubGhzReceiverCallback callback,
    void* context);
SubGhzProtocolDecoderBase*
    subghz_receiver_search_decoder_base_by_name(SubGhzReceiver* instance, const char* name);
