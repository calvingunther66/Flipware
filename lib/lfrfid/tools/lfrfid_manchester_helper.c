#include "lfrfid_manchester_helper.h"

#include <string.h>
#include <bit_lib/bit_lib.h>

ManchesterEvent lfrfid_manchester_classify_event(
    bool level,
    uint32_t duration,
    const LfrfidManchesterTiming* timing) {
    ManchesterEvent event = ManchesterEventReset;

    if(duration > timing->short_low && duration < timing->short_high) {
        event = !level ? ManchesterEventShortHigh : ManchesterEventShortLow;
    } else if(duration > timing->long_low && duration < timing->long_high) {
        event = !level ? ManchesterEventLongHigh : ManchesterEventLongLow;
    }

    return event;
}

bool lfrfid_manchester_decode_step(
    ManchesterState* state,
    bool level,
    uint32_t duration,
    const LfrfidManchesterTiming* timing,
    bool* data_out) {
    ManchesterEvent event = lfrfid_manchester_classify_event(level, duration, timing);
    if(event == ManchesterEventReset) {
        return false;
    }

    return manchester_advance(*state, event, state, data_out);
}

void lfrfid_manchester_buffer_reset(
    ManchesterState* state,
    uint8_t* encoded_data,
    size_t encoded_data_size) {
    if(encoded_data && encoded_data_size > 0) {
        memset(encoded_data, 0, encoded_data_size);
    }
    manchester_advance(*state, ManchesterEventReset, state, NULL);
}

bool lfrfid_manchester_buffer_feed(
    ManchesterState* state,
    uint8_t* encoded_data,
    size_t encoded_data_size,
    bool level,
    uint32_t duration,
    const LfrfidManchesterTiming* timing) {
    bool data = false;
    if(!lfrfid_manchester_decode_step(state, level, duration, timing, &data)) {
        return false;
    }

    bit_lib_push_bit(encoded_data, encoded_data_size, data);
    return true;
}
