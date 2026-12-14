#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define RECORD_EXPANSION "expansion"

typedef struct Expansion Expansion;

typedef void (*ExpansionCoprocCallback)(
    void* context,
    uint16_t job_id,
    bool is_error,
    const uint8_t* data,
    size_t data_size);

bool expansion_is_connected(Expansion* instance);
void expansion_set_coproc_callback(
    Expansion* instance,
    ExpansionCoprocCallback callback,
    void* context);
bool expansion_coproc_send(
    Expansion* instance,
    uint16_t job_id,
    uint8_t task_type,
    const uint8_t* data,
    size_t data_size);
