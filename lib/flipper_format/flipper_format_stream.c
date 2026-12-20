#include <inttypes.h>
#include <string.h>
#ifndef FLIPPER_STREAM_LITE
#include <stdio.h>
#endif
#include <toolbox/hex.h>
#include <toolbox/strint.h>
#include <core/check.h>
#include "flipper_format_stream.h"
#include "flipper_format_stream_i.h"

static inline bool flipper_format_stream_is_space(char c) {
    return c == ' ' || c == '\t' || c == flipper_format_eolr;
}

static bool flipper_format_stream_write(Stream* stream, const void* data, size_t data_size) {
    size_t bytes_written = stream_write(stream, data, data_size);
    return bytes_written == data_size;
}

static bool flipper_format_stream_write_key(Stream* stream, const char* key) {
    bool result = false;

    do {
        if(!flipper_format_stream_write(stream, key, strlen(key))) break;
        if(!flipper_format_stream_write(stream, &flipper_format_delimiter, 1)) break;
        if(!flipper_format_stream_write(stream, " ", 1)) break;
        result = true;
    } while(false);

    return result;
}

bool flipper_format_stream_write_eol(Stream* stream) {
    return flipper_format_stream_write(stream, &flipper_format_eoln, 1);
}

static bool flipper_format_stream_read_valid_key(Stream* stream, FuriString* key) {
    furi_string_reset(key);
    const size_t buffer_size = 32;
    uint8_t buffer[buffer_size];

    bool found = false;
    bool error = false;
    bool accumulate = true;
    bool new_line = true;

    while(true) {
        size_t was_read = stream_read(stream, buffer, buffer_size);
        if(was_read == 0) break;

        for(size_t i = 0; i < was_read; i++) {
            uint8_t data = buffer[i];
            if(data == flipper_format_eoln) {
                // EOL found, clean data, start accumulating data and set the new_line flag
                furi_string_reset(key);
                accumulate = true;
                new_line = true;
            } else if(data == flipper_format_eolr) {
                // ignore
            } else if(data == flipper_format_comment && new_line) {
                // if there is a comment character and we are at the beginning of a new line
                // do not accumulate comment data and reset the new_line flag
                accumulate = false;
                new_line = false;
            } else if(data == flipper_format_delimiter) {
                if(new_line) {
                    // we are on a "new line" and found the delimiter
                    // this can only be if we have previously found some kind of key, so
                    // clear the data, set the flag that we no longer want to accumulate data
                    // and reset the new_line flag
                    furi_string_reset(key);
                    accumulate = false;
                    new_line = false;
                } else {
                    // parse the delimiter only if we are accumulating data
                    if(accumulate) {
                        // we found the delimiter, move the rw pointer to the delimiter location
                        // and signal that we have found something
                        if(!stream_seek(stream, i - was_read, StreamOffsetFromCurrent)) {
                            error = true;
                            break;
                        }

                        found = true;
                        break;
                    }
                }
            } else {
                // just new symbol, reset the new_line flag
                new_line = false;
                if(accumulate) {
                    // and accumulate data if we want
                    furi_string_push_back(key, data);
                }
            }
        }

        if(found || error) break;
    }

    return found;
}

bool flipper_format_stream_seek_to_key(Stream* stream, const char* key, bool strict_mode) {
    bool found = false;
    FuriString* read_key;

    read_key = furi_string_alloc();

    while(!stream_eof(stream)) {
        if(flipper_format_stream_read_valid_key(stream, read_key)) {
            if(furi_string_cmp_str(read_key, key) == 0) {
                if(!stream_seek(stream, 2, StreamOffsetFromCurrent)) break;

                found = true;
                break;
            } else if(strict_mode) {
                found = false;
                break;
            }
        }
    }
    furi_string_free(read_key);

    return found;
}

static bool flipper_format_stream_read_value(Stream* stream, FuriString* value, bool* last) {
    enum {
        LeadingSpace,
        ReadValue,
        TrailingSpace
    } state = LeadingSpace;
    const size_t buffer_size = 32;
    uint8_t buffer[buffer_size];
    bool result = false;
    bool error = false;

    furi_string_reset(value);

    while(true) {
        size_t was_read = stream_read(stream, buffer, buffer_size);

        if(was_read == 0) {
            if(state != LeadingSpace && stream_eof(stream)) {
                result = true;
                *last = true;
            } else {
                error = true;
            }
        }

        for(uint16_t i = 0; i < was_read; i++) {
            const uint8_t data = buffer[i];

            if(state == LeadingSpace) {
                if(flipper_format_stream_is_space(data)) {
                    continue;
                } else if(data == flipper_format_eoln) {
                    stream_seek(stream, i - was_read, StreamOffsetFromCurrent);
                    error = true;
                    break;
                } else {
                    state = ReadValue;
                    furi_string_push_back(value, data);
                }
            } else if(state == ReadValue) {
                if(flipper_format_stream_is_space(data)) {
                    state = TrailingSpace;
                } else if(data == flipper_format_eoln) {
                    if(!stream_seek(stream, i - was_read, StreamOffsetFromCurrent)) {
                        error = true;
                    } else {
                        result = true;
                        *last = true;
                    }
                    break;
                } else {
                    furi_string_push_back(value, data);
                }
            } else if(state == TrailingSpace) {
                if(flipper_format_stream_is_space(data)) {
                    continue;
                } else if(!stream_seek(stream, i - was_read, StreamOffsetFromCurrent)) {
                    error = true;
                } else {
                    *last = (data == flipper_format_eoln);
                    result = true;
                }
                break;
            }
        }

        if(error || result) break;
    }

    return result;
}

static bool flipper_format_stream_read_line(Stream* stream, FuriString* str_result) {
    furi_string_reset(str_result);
    const size_t buffer_size = 32;
    uint8_t buffer[buffer_size];

    do {
        size_t was_read = stream_read(stream, buffer, buffer_size);
        if(was_read == 0) break;

        bool result = false;
        bool error = false;

        for(size_t i = 0; i < was_read; i++) {
            uint8_t data = buffer[i];
            if(data == flipper_format_eoln) {
                if(!stream_seek(stream, i - was_read, StreamOffsetFromCurrent)) {
                    error = true;
                    break;
                }

                result = true;
                break;
            } else if(data == flipper_format_eolr) {
                // Ignore
            } else {
                furi_string_push_back(str_result, data);
            }
        }

        if(result || error) {
            break;
        }
    } while(true);

    return furi_string_size(str_result) != 0;
}

static bool flipper_format_stream_seek_to_next_line(Stream* stream) {
    const size_t buffer_size = 32;
    uint8_t buffer[buffer_size];
    bool result = false;
    bool error = false;

    do {
        size_t was_read = stream_read(stream, buffer, buffer_size);
        if(was_read == 0) {
            if(stream_eof(stream)) {
                result = true;
                break;
            }
        }

        for(size_t i = 0; i < was_read; i++) {
            if(buffer[i] == flipper_format_eoln) {
                if(!stream_seek(stream, i - was_read, StreamOffsetFromCurrent)) {
                    error = true;
                    break;
                }

                result = true;
                break;
            }
        }

        if(result || error) {
            break;
        }
    } while(true);

    return result;
}

#define FLIPPER_FORMAT_STREAM_WRITE_BUF_SIZE 128U
#define FLIPPER_FORMAT_STREAM_FLOAT_RESERVE  64U

static const char flipper_format_hex_digits[] = "0123456789ABCDEF";

static size_t flipper_format_stream_format_uint32(char* out, uint32_t value) {
    char tmp[10];
    size_t len = 0;

    do {
        tmp[len++] = (char)('0' + (value % 10U));
        value /= 10U;
    } while(value != 0U);

    for(size_t i = 0; i < len; i++) {
        out[i] = tmp[len - 1U - i];
    }

    return len;
}

static size_t flipper_format_stream_format_int32(char* out, int32_t value) {
    uint32_t magnitude;
    size_t pos = 0;

    if(value < 0) {
        out[pos++] = '-';
        magnitude = (uint32_t)0 - (uint32_t)value;
    } else {
        magnitude = (uint32_t)value;
    }

    return pos + flipper_format_stream_format_uint32(out + pos, magnitude);
}

static size_t flipper_format_stream_format_hex_u8(char* out, uint8_t value) {
    out[0] = flipper_format_hex_digits[value >> 4];
    out[1] = flipper_format_hex_digits[value & 0x0FU];
    return 2U;
}

static size_t flipper_format_stream_format_hex_u64(char* out, uint64_t value) {
    for(size_t i = 0; i < 16U; i++) {
        out[15U - i] = flipper_format_hex_digits[value & 0x0FU];
        value >>= 4;
    }
    return 16U;
}

static size_t flipper_format_stream_format_bool(char* out, bool value) {
    if(value) {
        memcpy(out, "true", 4U);
        return 4U;
    } else {
        memcpy(out, "false", 5U);
        return 5U;
    }
}

static size_t flipper_format_stream_max_token_size(FlipperStreamValue type) {
    switch(type) {
    case FlipperStreamValueHex:
        return 2U;
#ifndef FLIPPER_STREAM_LITE
    case FlipperStreamValueFloat:
        return FLIPPER_FORMAT_STREAM_FLOAT_RESERVE;
#endif
    case FlipperStreamValueInt32:
        return 11U;
    case FlipperStreamValueUint32:
        return 10U;
    case FlipperStreamValueHexUint64:
        return 16U;
    case FlipperStreamValueBool:
        return 5U;
    default:
        furi_crash("Unknown FF type");
    }
}

static bool flipper_format_stream_flush_buf(Stream* stream, char* buf, size_t* buf_len) {
    if(*buf_len == 0U) {
        return true;
    }
    bool ok = flipper_format_stream_write(stream, buf, *buf_len);
    *buf_len = 0U;
    return ok;
}

bool flipper_format_stream_write_value_line(Stream* stream, FlipperStreamWriteData* write_data) {
    if(write_data->type == FlipperStreamValueIgnore) {
        return true;
    }

    if(!flipper_format_stream_write_key(stream, write_data->key)) {
        return false;
    }

    if(write_data->type == FlipperStreamValueStr) {
        const char* data = write_data->data;
        const size_t len = strlen(data);
        if(len > 0U && !flipper_format_stream_write(stream, data, len)) {
            return false;
        }
        return flipper_format_stream_write_eol(stream);
    }

    char buf[FLIPPER_FORMAT_STREAM_WRITE_BUF_SIZE];
    size_t buf_len = 0U;

    if(write_data->data_size > 0U) {
        const size_t reserve = flipper_format_stream_max_token_size(write_data->type) + 1U;

        for(size_t i = 0; i < write_data->data_size; i++) {
            if((sizeof(buf) - buf_len) < reserve) {
                if(!flipper_format_stream_flush_buf(stream, buf, &buf_len)) {
                    return false;
                }
            }

            switch(write_data->type) {
            case FlipperStreamValueHex: {
                const uint8_t* data = write_data->data;
                buf_len += flipper_format_stream_format_hex_u8(buf + buf_len, data[i]);
            } break;
#ifndef FLIPPER_STREAM_LITE
            case FlipperStreamValueFloat: {
                const float* data = write_data->data;
                const size_t avail = sizeof(buf) - buf_len - 1U;
                const int written = snprintf(buf + buf_len, avail, "%f", (double)data[i]);
                if(written < 0 || (size_t)written >= avail) {
                    return false;
                }
                buf_len += (size_t)written;
            } break;
#endif
            case FlipperStreamValueInt32: {
                const int32_t* data = write_data->data;
                buf_len += flipper_format_stream_format_int32(buf + buf_len, data[i]);
            } break;
            case FlipperStreamValueUint32: {
                const uint32_t* data = write_data->data;
                buf_len += flipper_format_stream_format_uint32(buf + buf_len, data[i]);
            } break;
            case FlipperStreamValueHexUint64: {
                const uint64_t* data = write_data->data;
                buf_len += flipper_format_stream_format_hex_u64(buf + buf_len, data[i]);
            } break;
            case FlipperStreamValueBool: {
                const bool* data = write_data->data;
                buf_len += flipper_format_stream_format_bool(buf + buf_len, data[i]);
            } break;
            default:
                furi_crash("Unknown FF type");
            }

            if((i + 1U) < write_data->data_size) {
                buf[buf_len++] = ' ';
            }
        }
    }

    if(buf_len == sizeof(buf)) {
        if(!flipper_format_stream_flush_buf(stream, buf, &buf_len)) {
            return false;
        }
    }
    buf[buf_len++] = flipper_format_eoln;

    return flipper_format_stream_flush_buf(stream, buf, &buf_len);
}

bool flipper_format_stream_read_value_line(
    Stream* stream,
    const char* key,
    FlipperStreamValue type,
    void* _data,
    size_t data_size,
    bool strict_mode) {
    bool result = false;

    do {
        if(!flipper_format_stream_seek_to_key(stream, key, strict_mode)) break;

        if(type == FlipperStreamValueStr) {
            FuriString* data = (FuriString*)_data;
            if(flipper_format_stream_read_line(stream, data)) {
                result = true;
                break;
            }
        } else {
            result = true;
            FuriString* value;
            value = furi_string_alloc();

            for(size_t i = 0; i < data_size; i++) {
                bool last = false;
                result = flipper_format_stream_read_value(stream, value, &last);
                if(result) {
                    int scan_values = 0;

                    switch(type) {
                    case FlipperStreamValueHex: {
                        uint8_t* data = _data;
                        if(furi_string_size(value) >= 2) {
                            // sscanf "%02X" does not work here
                            if(hex_char_to_uint8(
                                   furi_string_get_char(value, 0),
                                   furi_string_get_char(value, 1),
                                   &data[i])) {
                                scan_values = 1;
                            }
                        }
                    }; break;
#ifndef FLIPPER_STREAM_LITE
                    case FlipperStreamValueFloat: {
                        float* data = _data;
                        // newlib-nano does not have sscanf for floats
                        // scan_values = sscanf(furi_string_get_cstr(value), "%f", &data[i]);
                        char* end_char;
                        data[i] = strtof(furi_string_get_cstr(value), &end_char);
                        if(*end_char == 0) {
                            // most likely ok
                            scan_values = 1;
                        }
                    }; break;
#endif
                    case FlipperStreamValueInt32: {
                        int32_t* data = _data;
                        if(strint_to_int32(furi_string_get_cstr(value), NULL, &data[i], 10) ==
                           StrintParseNoError) {
                            scan_values = 1;
                        }
                    }; break;
                    case FlipperStreamValueUint32: {
                        uint32_t* data = _data;
                        if(strint_to_uint32(furi_string_get_cstr(value), NULL, &data[i], 10) ==
                           StrintParseNoError) {
                            scan_values = 1;
                        }
                    }; break;
                    case FlipperStreamValueHexUint64: {
                        uint64_t* data = _data;
                        if(furi_string_size(value) >= 16) {
                            if(hex_chars_to_uint64(furi_string_get_cstr(value), &data[i])) {
                                scan_values = 1;
                            }
                        }
                    }; break;
                    case FlipperStreamValueBool: {
                        bool* data = _data;
                        data[i] = !furi_string_cmpi(value, "true");
                        scan_values = 1;
                    }; break;
                    default:
                        furi_crash("Unknown FF type");
                    }

                    if(scan_values != 1) {
                        result = false;
                        break;
                    }
                } else {
                    break;
                }

                if(last && ((i + 1) != data_size)) {
                    result = false;
                    break;
                }
            }

            furi_string_free(value);
        }
    } while(false);

    return result;
}

bool flipper_format_stream_get_value_count(
    Stream* stream,
    const char* key,
    uint32_t* count,
    bool strict_mode) {
    bool result = false;
    bool last = false;

    FuriString* value;
    value = furi_string_alloc();

    uint32_t position = stream_tell(stream);
    do {
        if(!flipper_format_stream_seek_to_key(stream, key, strict_mode)) break;
        *count = 0;

        result = true;
        while(true) {
            if(!flipper_format_stream_read_value(stream, value, &last)) {
                result = false;
                break;
            }

            *count = *count + 1;
            if(last) break;
        }

    } while(false);

    if(!stream_seek(stream, position, StreamOffsetFromStart)) {
        result = false;
    }

    furi_string_free(value);
    return result;
}

bool flipper_format_stream_delete_key_and_write(
    Stream* stream,
    FlipperStreamWriteData* write_data,
    bool strict_mode) {
    bool result = false;

    do {
        size_t size = stream_size(stream);
        if(size == 0) break;

        if(!stream_rewind(stream)) break;

        // find key
        if(!flipper_format_stream_seek_to_key(stream, write_data->key, strict_mode)) break;

        // get key start position
        size_t start_position = stream_tell(stream) - strlen(write_data->key);
        if(start_position >= 2) {
            start_position -= 2;
        } else {
            // something wrong
            break;
        }

        // get value end position
        if(!flipper_format_stream_seek_to_next_line(stream)) break;
        size_t end_position = stream_tell(stream);
        // newline symbol
        if(end_position < size) {
            end_position += 1;
        }

        if(!stream_seek(stream, start_position, StreamOffsetFromStart)) break;
        if(!stream_delete_and_insert(
               stream,
               end_position - start_position,
               (StreamWriteCB)flipper_format_stream_write_value_line,
               write_data))
            break;

        result = true;
    } while(false);

    return result;
}

bool flipper_format_stream_write_comment_cstr(Stream* stream, const char* data) {
    bool result = false;
    do {
        const char comment_buffer[2] = {flipper_format_comment, ' '};
        result = flipper_format_stream_write(stream, comment_buffer, sizeof(comment_buffer));
        if(!result) break;

        result = flipper_format_stream_write(stream, data, strlen(data));
        if(!result) break;

        result = flipper_format_stream_write_eol(stream);
    } while(false);

    return result;
}
