#pragma once

#include <stdbool.h>
#include <stddef.h>

typedef struct TextInput TextInput;
typedef void (*TextInputCallback)(void* context);

void text_input_reset(TextInput* text_input);
void text_input_set_header_text(TextInput* text_input, const char* text);
void text_input_set_minimum_length(TextInput* text_input, size_t minimum_length);
void text_input_set_result_callback(
    TextInput* text_input,
    TextInputCallback callback,
    void* callback_context,
    char* text_buffer,
    size_t text_buffer_size,
    bool clear_default_text);
