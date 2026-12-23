#pragma once

#include <stddef.h>
#include <stdint.h>
#include "furi_hal_resources.h"

typedef struct Iso14443_3aSignal Iso14443_3aSignal;

static inline Iso14443_3aSignal* iso14443_3a_signal_alloc(const GpioPin* pin) {
    (void)pin;
    return NULL;
}

static inline void iso14443_3a_signal_free(Iso14443_3aSignal* signal) {
    (void)signal;
}

static inline void iso14443_3a_signal_tx(
    Iso14443_3aSignal* signal,
    const uint8_t* tx_data,
    const uint8_t* tx_parity,
    size_t tx_bits) {
    (void)signal;
    (void)tx_data;
    (void)tx_parity;
    (void)tx_bits;
}
