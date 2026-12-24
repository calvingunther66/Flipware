#pragma once

#include "../js_modules.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

typedef struct {
    uint8_t* data;
    size_t len;
    bool allocated;
} JsBusTxBuf;

static inline bool
    js_bus_check_arg_count_range(struct mjs* mjs, size_t min_count, size_t max_count) {
    size_t num_args = mjs_nargs(mjs);
    if(num_args < min_count || num_args > max_count) {
        js_ret_bad_args(mjs, "Wrong argument count");
        return false;
    }
    return true;
}

static inline void js_bus_tx_buf_free(JsBusTxBuf* buf) {
    if(buf->allocated) {
        free(buf->data);
        buf->data = NULL;
        buf->len = 0;
        buf->allocated = false;
    }
}

static inline bool js_bus_parse_tx_buf(struct mjs* mjs, size_t arg_index, JsBusTxBuf* out) {
    out->data = NULL;
    out->len = 0;
    out->allocated = false;

    mjs_val_t tx_buf_arg = mjs_arg(mjs, arg_index);
    if(mjs_is_array(tx_buf_arg)) {
        size_t tx_len = mjs_array_length(mjs, tx_buf_arg);
        if(tx_len == 0) {
            js_ret_bad_args(mjs, "Data array must not be empty");
            return false;
        }
        uint8_t* tx_buf = malloc(tx_len);
        for(size_t i = 0; i < tx_len; i++) {
            mjs_val_t val = mjs_array_get(mjs, tx_buf_arg, i);
            if(!mjs_is_number(val)) {
                js_ret_bad_args(mjs, "Data array must contain only numbers");
                free(tx_buf);
                return false;
            }
            uint32_t byte_val = mjs_get_int32(mjs, val);
            if(byte_val > 0xFF) {
                js_ret_bad_args(mjs, "Data array values must be 0-255");
                free(tx_buf);
                return false;
            }
            tx_buf[i] = byte_val;
        }
        out->data = tx_buf;
        out->len = tx_len;
        out->allocated = true;
        return true;
    } else if(mjs_is_typed_array(tx_buf_arg)) {
        mjs_val_t array_buf = tx_buf_arg;
        if(mjs_is_data_view(tx_buf_arg)) {
            array_buf = mjs_dataview_get_buf(mjs, tx_buf_arg);
        }
        size_t tx_len = 0;
        uint8_t* tx_buf = (uint8_t*)mjs_array_buf_get_ptr(mjs, array_buf, &tx_len);
        if(tx_len == 0) {
            js_ret_bad_args(mjs, "Data array must not be empty");
            return false;
        }
        out->data = tx_buf;
        out->len = tx_len;
        out->allocated = false;
        return true;
    } else {
        js_ret_bad_args(mjs, "Data must be an array, arraybuf or dataview");
        return false;
    }
}

static inline bool js_bus_parse_rx_len(struct mjs* mjs, size_t arg_index, size_t* rx_len) {
    mjs_val_t rx_len_arg = mjs_arg(mjs, arg_index);
    if(!mjs_is_number(rx_len_arg)) {
        js_ret_bad_args(mjs, "Length must be a number");
        return false;
    }
    *rx_len = mjs_get_int32(mjs, rx_len_arg);
    if(*rx_len == 0) {
        js_ret_bad_args(mjs, "Length must not zero");
        return false;
    }
    return true;
}

static inline bool js_bus_parse_optional_timeout(
    struct mjs* mjs,
    size_t arg_index,
    uint32_t default_timeout,
    uint32_t* timeout) {
    *timeout = default_timeout;
    size_t num_args = mjs_nargs(mjs);
    if(num_args > arg_index) { // Timeout is optional argument
        mjs_val_t timeout_arg = mjs_arg(mjs, arg_index);
        if(!mjs_is_number(timeout_arg)) {
            js_ret_bad_args(mjs, "Timeout must be a number");
            return false;
        }
        *timeout = mjs_get_int32(mjs, timeout_arg);
    }
    return true;
}
