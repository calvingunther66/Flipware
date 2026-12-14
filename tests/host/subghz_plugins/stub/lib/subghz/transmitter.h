#pragma once
#include <lib/subghz/environment.h>
#include <lib/subghz/subghz_worker.h>

typedef struct SubGhzTransmitter SubGhzTransmitter;

SubGhzTransmitter* subghz_transmitter_alloc_init(SubGhzEnvironment* environment, const char* name);
void subghz_transmitter_free(SubGhzTransmitter* instance);
SubGhzProtocolStatus
    subghz_transmitter_deserialize(SubGhzTransmitter* instance, FlipperFormat* flipper_format);
void subghz_transmitter_stop(SubGhzTransmitter* instance);
void* subghz_transmitter_get_protocol_instance(SubGhzTransmitter* instance);
int32_t subghz_transmitter_yield(void* context);
