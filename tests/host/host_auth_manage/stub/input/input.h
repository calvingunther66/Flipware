#pragma once
typedef enum {
    InputKeyOk,
    InputKeyBack
} InputKey;
typedef enum {
    InputTypeShort,
    InputTypeLong
} InputType;
typedef enum {
    INPUT_SEQUENCE_SOURCE_HARDWARE = 0
} InputSequenceSource;
typedef struct InputEvent {
    InputKey key;
    InputType type;
    InputSequenceSource sequence_source;
} InputEvent;
