#pragma once

#include <stdint.h>

#define INPUT_SEQUENCE_SOURCE_HARDWARE 0x00
#define INPUT_SEQUENCE_SOURCE_SOFTWARE 0xFF

typedef enum {
    InputKeyUp,
    InputKeyDown,
    InputKeyRight,
    InputKeyLeft,
    InputKeyOk,
    InputKeyBack,
    InputKeyMAX,
} InputKey;

typedef enum {
    InputTypePress,
    InputTypeRelease,
    InputTypeShort,
    InputTypeLong,
    InputTypeRepeat,
    InputTypeMAX,
} InputType;

typedef struct {
    union {
        uint32_t sequence;
        struct {
            uint8_t sequence_source;
            uint32_t sequence_counter : 24;
        };
    };
    InputKey key;
    InputType type;
} InputEvent;
