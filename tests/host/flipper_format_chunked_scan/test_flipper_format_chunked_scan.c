#include <assert.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <furi.h>
#include <toolbox/stream/stream.h>
#include <toolbox/stream/stream_i.h>
#include <flipper_format/flipper_format_stream.h>
#include <flipper_format/flipper_format_stream_i.h>

/* ---- Allocation counter via --wrap=furi_string_alloc ---- */

extern FuriString* __real_furi_string_alloc(void);
static size_t g_furi_string_alloc_calls = 0U;

FuriString* __wrap_furi_string_alloc(void) {
    g_furi_string_alloc_calls++;
    return __real_furi_string_alloc();
}

/* ---- Instrumented in-memory Stream ---- */

typedef struct {
    Stream base;
    const uint8_t* data;
    size_t size;
    size_t pos;
    size_t read_calls;
    size_t read_bytes;
    size_t seek_calls;
    size_t backward_seek_calls;
    bool fail_read_at_pos;
    size_t fail_read_pos;
    bool fail_next_seek;
} CountingStream;

static void cs_free(Stream* stream) {
    (void)stream;
}

static bool cs_eof(Stream* stream) {
    CountingStream* cs = (CountingStream*)stream;
    return cs->pos >= cs->size;
}

static void cs_clean(Stream* stream) {
    CountingStream* cs = (CountingStream*)stream;
    cs->pos = 0U;
    cs->size = 0U;
}

static bool cs_seek(Stream* stream, int32_t offset, StreamOffset offset_type) {
    CountingStream* cs = (CountingStream*)stream;
    cs->seek_calls++;
    if(offset_type == StreamOffsetFromCurrent && offset < 0) {
        cs->backward_seek_calls++;
    }
    if(cs->fail_next_seek) {
        cs->fail_next_seek = false;
        return false;
    }

    int64_t target = 0;
    if(offset_type == StreamOffsetFromStart) {
        target = (int64_t)offset;
    } else if(offset_type == StreamOffsetFromCurrent) {
        target = (int64_t)cs->pos + (int64_t)offset;
    } else if(offset_type == StreamOffsetFromEnd) {
        target = (int64_t)cs->size + (int64_t)offset;
    } else {
        return false;
    }

    if(target < 0 || (size_t)target > cs->size) {
        return false;
    }
    cs->pos = (size_t)target;
    return true;
}

static size_t cs_tell(Stream* stream) {
    CountingStream* cs = (CountingStream*)stream;
    return cs->pos;
}

static size_t cs_size(Stream* stream) {
    CountingStream* cs = (CountingStream*)stream;
    return cs->size;
}

static size_t cs_write(Stream* stream, const uint8_t* data, size_t size) {
    (void)stream;
    (void)data;
    (void)size;
    return 0U;
}

static size_t cs_read(Stream* stream, uint8_t* data, size_t count) {
    CountingStream* cs = (CountingStream*)stream;
    cs->read_calls++;
    if(cs->fail_read_at_pos && cs->pos >= cs->fail_read_pos) {
        return 0U;
    }
    if(cs->pos >= cs->size) {
        return 0U;
    }
    size_t avail = cs->size - cs->pos;
    if(count > avail) {
        count = avail;
    }
    memcpy(data, cs->data + cs->pos, count);
    cs->pos += count;
    cs->read_bytes += count;
    return count;
}

static bool cs_delete_and_insert(
    Stream* stream,
    size_t delete_size,
    StreamWriteCB write_cb,
    const void* ctx) {
    (void)stream;
    (void)delete_size;
    (void)write_cb;
    (void)ctx;
    return false;
}

static const StreamVTable cs_vtable = {
    .free = cs_free,
    .eof = cs_eof,
    .clean = cs_clean,
    .seek = cs_seek,
    .tell = cs_tell,
    .size = cs_size,
    .write = cs_write,
    .read = cs_read,
    .delete_and_insert = cs_delete_and_insert,
};

static void cs_init(CountingStream* cs, const char* text) {
    memset(cs, 0, sizeof(*cs));
    cs->base.vtable = &cs_vtable;
    cs->data = (const uint8_t*)text;
    cs->size = strlen(text);
}

static void cs_reset_counts(CountingStream* cs) {
    cs->read_calls = 0U;
    cs->read_bytes = 0U;
    cs->seek_calls = 0U;
    cs->backward_seek_calls = 0U;
    g_furi_string_alloc_calls = 0U;
}

/* ---- Tests ---- */

static void verify_standard_document(const char* doc) {
    CountingStream cs;
    cs_init(&cs, doc);
    Stream* s = &cs.base;

    FuriString* str = furi_string_alloc();
    uint32_t count = 0U;

    assert(flipper_format_stream_read_value_line(
        s, "Filetype", FlipperStreamValueStr, str, 1, false));
    assert(furi_string_cmp_str(str, "Flipper File test") == 0);

    uint32_t version = 0U;
    assert(flipper_format_stream_read_value_line(
        s, "Version", FlipperStreamValueUint32, &version, 1, false));
    assert(version == 666U);

    assert(flipper_format_stream_read_value_line(
        s, "String data", FlipperStreamValueStr, str, 1, false));
    assert(furi_string_cmp_str(str, "String") == 0);

    const int32_t exp_int[] = {1234, -6345, 7813, 0, -2147483647, INT32_MAX};
    int32_t got_int[6] = {0};
    assert(flipper_format_stream_get_value_count(s, "Int32 data", &count, false));
    assert(count == 6U);
    assert(flipper_format_stream_read_value_line(
        s, "Int32 data", FlipperStreamValueInt32, got_int, 6, false));
    assert(memcmp(got_int, exp_int, sizeof(exp_int)) == 0);

    const uint32_t exp_uint[] = {1234U, 0U, 5678U, 9098U, UINT32_MAX};
    uint32_t got_uint[5] = {0};
    assert(flipper_format_stream_get_value_count(s, "Uint32 data", &count, false));
    assert(count == 5U);
    assert(flipper_format_stream_read_value_line(
        s, "Uint32 data", FlipperStreamValueUint32, got_uint, 5, false));
    assert(memcmp(got_uint, exp_uint, sizeof(exp_uint)) == 0);

#ifndef FLIPPER_STREAM_LITE
    const float exp_float[] = {1.5f, -1000.25f, 0.0f};
    float got_float[3] = {0};
    assert(flipper_format_stream_get_value_count(s, "Float data", &count, false));
    assert(count == 3U);
    assert(flipper_format_stream_read_value_line(
        s, "Float data", FlipperStreamValueFloat, got_float, 3, false));
    for(size_t i = 0; i < 3U; i++) {
        assert(fabsf(got_float[i] - exp_float[i]) < 1e-5f);
    }
#endif

    const bool exp_bool[] = {true, false, true, true, false};
    bool got_bool[5] = {0};
    assert(flipper_format_stream_get_value_count(s, "Bool data", &count, false));
    assert(count == 5U);
    assert(flipper_format_stream_read_value_line(
        s, "Bool data", FlipperStreamValueBool, got_bool, 5, false));
    assert(memcmp(got_bool, exp_bool, sizeof(exp_bool)) == 0);

    const uint64_t exp_hex64[] = {0x0123456789ABCDEFULL, 0xFEDCBA9876543210ULL};
    uint64_t got_hex64[2] = {0};
    assert(flipper_format_stream_get_value_count(s, "Hex64 data", &count, false));
    assert(count == 2U);
    assert(flipper_format_stream_read_value_line(
        s, "Hex64 data", FlipperStreamValueHexUint64, got_hex64, 2, false));
    assert(memcmp(got_hex64, exp_hex64, sizeof(exp_hex64)) == 0);

    const uint8_t exp_hex[] = {0xDE, 0xAD, 0xBE, 0xEF};
    uint8_t got_hex[4] = {0};
    assert(flipper_format_stream_get_value_count(s, "Hex data", &count, false));
    assert(count == 4U);
    assert(flipper_format_stream_read_value_line(
        s, "Hex data", FlipperStreamValueHex, got_hex, 4, false));
    assert(memcmp(got_hex, exp_hex, sizeof(exp_hex)) == 0);

    furi_string_free(str);
}

static void test_formats_and_whitespace(void) {
    const char* doc_nix = "Filetype: Flipper File test\n"
                          "Version: 666\n"
                          "# comment\n"
                          "String data: String\n"
                          "Int32 data: 1234 -6345 7813 0 -2147483647 2147483647\n"
                          "Uint32 data: 1234 0 5678 9098 4294967295\n"
                          "Float data: 1.5 -1000.25 0.0\n"
                          "Bool data: true false TRUE True other\n"
                          "Hex64 data: 0123456789ABCDEF fedcba9876543210\n"
                          "Hex data: DE AD BE EF";

    const char* doc_win = "Filetype: Flipper File test\r\n"
                          "Version: 666\r\n"
                          "# comment\r\n"
                          "String data: String\r\n"
                          "Int32 data: 1234 -6345 7813 0 -2147483647 2147483647\r\n"
                          "Uint32 data: 1234 0 5678 9098 4294967295\r\n"
                          "Float data: 1.5 -1000.25 0.0\r\n"
                          "Bool data: true false TRUE True other\r\n"
                          "Hex64 data: 0123456789ABCDEF fedcba9876543210\r\n"
                          "Hex data: DE AD BE EF\r\n";

    const char* doc_odd = "Filetype: Flipper File test\n"
                          "Version: \t 666\t\t\r\n"
                          "# comment\n"
                          "String data: String\r\n"
                          "Int32 data:   1234\t-6345  7813   0 -2147483647 2147483647 \t \n"
                          "Uint32 data:\t  1234  0   5678   9098  4294967295  \r\n"
                          "Float data: 1.5\t \t-1000.25  0.0\n"
                          "Bool data:\t\ttrue   false\tTRUE  True\tother\t\n"
                          "Hex64 data:   0123456789ABCDEF\tfedcba9876543210  \n"
                          "Hex data: DE AD BE EF\t   ";

    verify_standard_document(doc_nix);
    verify_standard_document(doc_win);
    verify_standard_document(doc_odd);
}

static void test_chunk_boundary_splits(void) {
    /* Place tokens across every byte offset around the 128-byte read boundary. */
    for(size_t pad = 110U; pad <= 140U; pad++) {
        char doc[512];
        size_t pos = 0U;
        pos += (size_t)snprintf(doc + pos, sizeof(doc) - pos, "Data: ");
        for(size_t i = 0; i < pad; i++) {
            doc[pos++] = (i % 3U == 0U) ? '\t' : ' ';
        }
        pos += (size_t)snprintf(
            doc + pos, sizeof(doc) - pos, "1234567890 42 987654321\r\nAfter: 77\n");
        assert(pos < sizeof(doc));

        CountingStream cs;
        cs_init(&cs, doc);
        Stream* s = &cs.base;

        uint32_t count = 0U;
        assert(flipper_format_stream_get_value_count(s, "Data", &count, false));
        assert(count == 3U);
        assert(stream_tell(s) == 0U);

        uint32_t vals[3] = {0};
        assert(flipper_format_stream_read_value_line(
            s, "Data", FlipperStreamValueUint32, vals, 3, false));
        assert(vals[0] == 1234567890U);
        assert(vals[1] == 42U);
        assert(vals[2] == 987654321U);

        /* Verify cursor is right at '\n' so subsequent key lookup works */
        assert(doc[stream_tell(s)] == '\n');
        uint32_t after = 0U;
        assert(flipper_format_stream_read_value_line(
            s, "After", FlipperStreamValueUint32, &after, 1, false));
        assert(after == 77U);
    }

    /* Token ending at exact byte 128 followed immediately by EOF (no newline) */
    {
        char doc[256];
        size_t pos = 0U;
        pos += (size_t)snprintf(doc + pos, sizeof(doc) - pos, "Key: ");
        /* Fill 124 spaces + "9876" = 128 bytes after "Key: " */
        for(size_t i = 0; i < 124U; i++) {
            doc[pos++] = ' ';
        }
        memcpy(doc + pos, "9876", 4U);
        pos += 4U;
        doc[pos] = '\0';

        CountingStream cs;
        cs_init(&cs, doc);
        Stream* s = &cs.base;

        uint32_t count = 0U;
        assert(flipper_format_stream_get_value_count(s, "Key", &count, false));
        assert(count == 1U);

        cs_reset_counts(&cs);
        uint32_t val = 0U;
        assert(flipper_format_stream_read_value_line(
            s, "Key", FlipperStreamValueUint32, &val, 1, false));
        assert(val == 9876U);
        assert(stream_eof(s));
        /* Only seek_to_key's backward seek (1), zero trailing seek at EOF */
        assert(cs.backward_seek_calls <= 1U);
    }
}

static void test_512_raw_timings_and_io_counts(void) {
    enum {
        N = 512
    };
    static char doc[8192];
    size_t pos = 0U;
    pos += (size_t)snprintf(doc + pos, sizeof(doc) - pos, "Raw_data: ");
    for(uint32_t i = 0; i < N; i++) {
        uint32_t timing = 500U + (i * 17U);
        pos +=
            (size_t)snprintf(doc + pos, sizeof(doc) - pos, "%s%u", (i == 0U) ? "" : " ", timing);
    }
    pos += (size_t)snprintf(doc + pos, sizeof(doc) - pos, "\nNext: 42\n");
    assert(pos < sizeof(doc));

    CountingStream cs;
    cs_init(&cs, doc);
    Stream* s = &cs.base;

    /* 1. Count tokens: zero heap allocations beyond seek_to_key, chunked reads, single rewind */
    cs_reset_counts(&cs);
    uint32_t count = 0U;
    assert(flipper_format_stream_get_value_count(s, "Raw_data", &count, false));
    assert(count == N);
    assert(stream_tell(s) == 0U);
    /* Only seek_to_key allocates a FuriString; value counting allocates 0 */
    assert(g_furi_string_alloc_calls == 1U);
    /* Line is ~2800 bytes => ~23 reads of 128B + 1 read in seek_to_key.
     * Baseline per-token scanning did >= 512 reads and >= 512 backward seeks. */
    assert(cs.read_calls <= 40U);
    assert(cs.backward_seek_calls <= 1U);
    assert(cs.seek_calls <= 3U);

    /* 2. Read all 512 uint32 values: chunked reads, at most 1 trailing backward seek */
    cs_reset_counts(&cs);
    uint32_t values[N];
    memset(values, 0, sizeof(values));
    assert(flipper_format_stream_read_value_line(
        s, "Raw_data", FlipperStreamValueUint32, values, N, false));
    for(uint32_t i = 0; i < N; i++) {
        assert(values[i] == 500U + (i * 17U));
    }
    /* Only seek_to_key allocates a FuriString; token parsing allocates 0 */
    assert(g_furi_string_alloc_calls == 1U);
    assert(cs.read_calls <= 40U);
    /* At most 1 backward seek in seek_to_key + 1 trailing backward seek in read_value_line */
    assert(cs.backward_seek_calls <= 2U);
    assert(cs.seek_calls <= 3U);

    printf(
        "512-value line metrics: read_calls=%zu, backward_seek_calls=%zu (baseline >=512)\n",
        cs.read_calls,
        cs.backward_seek_calls);

    /* Cursor must sit right at '\n' so the next key is found */
    assert(doc[stream_tell(s)] == '\n');
    uint32_t next_val = 0U;
    assert(flipper_format_stream_read_value_line(
        s, "Next", FlipperStreamValueUint32, &next_val, 1, false));
    assert(next_val == 42U);
}

static void test_errors_and_cursor_positions(void) {
    /* Empty value line with newline */
    {
        const char* doc = "Empty:   \t\r\nNext: 123\n";
        CountingStream cs;
        cs_init(&cs, doc);
        Stream* s = &cs.base;

        uint32_t count = 99U;
        assert(!flipper_format_stream_get_value_count(s, "Empty", &count, false));
        assert(count == 0U);
        assert(stream_tell(s) == 0U);

        uint32_t val = 0U;
        assert(!flipper_format_stream_read_value_line(
            s, "Empty", FlipperStreamValueUint32, &val, 1, false));
        assert(doc[stream_tell(s)] == '\n');

        assert(flipper_format_stream_read_value_line(
            s, "Next", FlipperStreamValueUint32, &val, 1, false));
        assert(val == 123U);
    }

    /* Empty value at EOF */
    {
        const char* doc = "Empty:   ";
        CountingStream cs;
        cs_init(&cs, doc);
        Stream* s = &cs.base;

        uint32_t count = 99U;
        assert(!flipper_format_stream_get_value_count(s, "Empty", &count, false));
        assert(count == 0U);
        assert(stream_tell(s) == 0U);

        uint32_t val = 0U;
        assert(!flipper_format_stream_read_value_line(
            s, "Empty", FlipperStreamValueUint32, &val, 1, false));
        assert(stream_eof(s));
    }

    /* Short array */
    {
        const char* doc = "Arr: 10 20\nNext: 55\n";
        CountingStream cs;
        cs_init(&cs, doc);
        Stream* s = &cs.base;

        uint32_t vals[3] = {0};
        assert(!flipper_format_stream_read_value_line(
            s, "Arr", FlipperStreamValueUint32, vals, 3, false));
        assert(doc[stream_tell(s)] == '\n');

        uint32_t next_val = 0U;
        assert(flipper_format_stream_read_value_line(
            s, "Next", FlipperStreamValueUint32, &next_val, 1, false));
        assert(next_val == 55U);
    }

    /* Partial read (fewer requested than available): cursor stops at next token */
    {
        const char* doc = "Arr: 10 20 30\nNext: 88\n";
        CountingStream cs;
        cs_init(&cs, doc);
        Stream* s = &cs.base;

        uint32_t vals[2] = {0};
        assert(flipper_format_stream_read_value_line(
            s, "Arr", FlipperStreamValueUint32, vals, 2, false));
        assert(vals[0] == 10U && vals[1] == 20U);
        assert(doc[stream_tell(s)] == '3');

        uint32_t next_val = 0U;
        assert(flipper_format_stream_read_value_line(
            s, "Next", FlipperStreamValueUint32, &next_val, 1, false));
        assert(next_val == 88U);
    }

    /* data_size == 0 */
    {
        const char* doc = "Arr: 10 20\n";
        CountingStream cs;
        cs_init(&cs, doc);
        Stream* s = &cs.base;
        uint32_t dummy = 0U;
        assert(flipper_format_stream_read_value_line(
            s, "Arr", FlipperStreamValueUint32, &dummy, 0, false));
        assert(doc[stream_tell(s)] == '1');
    }

    /* Malformed tokens */
    {
        const char* doc = "BadInt: 10 xyz 30\n"
                          "BadUint: -5\n"
                          "BadHex: DE Z9\n"
                          "BadHexShort: A\n"
                          "BadHex64: 0123456789ABCD\n"
                          "BadFloat: 1.5 nope\n"
                          "Next: 99\n";
        CountingStream cs;
        cs_init(&cs, doc);
        Stream* s = &cs.base;

        int32_t ints[3] = {0};
        assert(!flipper_format_stream_read_value_line(
            s, "BadInt", FlipperStreamValueInt32, ints, 3, false));
        assert(doc[stream_tell(s)] == '3');

        uint32_t u = 0U;
        assert(!flipper_format_stream_read_value_line(
            s, "BadUint", FlipperStreamValueUint32, &u, 1, false));
        assert(doc[stream_tell(s)] == '\n');

        uint8_t h[2] = {0};
        assert(!flipper_format_stream_read_value_line(
            s, "BadHex", FlipperStreamValueHex, h, 2, false));
        assert(doc[stream_tell(s)] == '\n');

        assert(!flipper_format_stream_read_value_line(
            s, "BadHexShort", FlipperStreamValueHex, h, 1, false));
        assert(doc[stream_tell(s)] == '\n');

        uint64_t h64 = 0U;
        assert(!flipper_format_stream_read_value_line(
            s, "BadHex64", FlipperStreamValueHexUint64, &h64, 1, false));
        assert(doc[stream_tell(s)] == '\n');

#ifndef FLIPPER_STREAM_LITE
        float f[2] = {0};
        assert(!flipper_format_stream_read_value_line(
            s, "BadFloat", FlipperStreamValueFloat, f, 2, false));
        assert(doc[stream_tell(s)] == '\n');
#endif

        uint32_t next_val = 0U;
        assert(flipper_format_stream_read_value_line(
            s, "Next", FlipperStreamValueUint32, &next_val, 1, false));
        assert(next_val == 99U);
    }

    /* Overlong invalid token (> 64 bytes and > 128 bytes) */
    {
        char doc[512];
        size_t pos = 0U;
        pos += (size_t)snprintf(doc + pos, sizeof(doc) - pos, "Huge: ");
        for(size_t i = 0; i < 160U; i++) {
            doc[pos++] = '9';
        }
        pos += (size_t)snprintf(doc + pos, sizeof(doc) - pos, " 12\nNext: 7\n");

        CountingStream cs;
        cs_init(&cs, doc);
        Stream* s = &cs.base;

        uint32_t count = 0U;
        assert(flipper_format_stream_get_value_count(s, "Huge", &count, false));
        assert(count == 2U);

        uint32_t vals[2] = {0};
        assert(!flipper_format_stream_read_value_line(
            s, "Huge", FlipperStreamValueUint32, vals, 2, false));
        assert(doc[stream_tell(s)] == '1');

        uint32_t next_val = 0U;
        assert(flipper_format_stream_read_value_line(
            s, "Next", FlipperStreamValueUint32, &next_val, 1, false));
        assert(next_val == 7U);
    }

    /* Simulated stream read error (returns 0 while not at EOF) */
    {
        const char* doc = "Key: 10 20 30\n";
        CountingStream cs;
        cs_init(&cs, doc);
        cs.fail_read_at_pos = true;
        cs.fail_read_pos = 5U; /* right after "Key: " */
        Stream* s = &cs.base;

        uint32_t count = 0U;
        assert(!flipper_format_stream_get_value_count(s, "Key", &count, false));
        assert(stream_tell(s) == 0U);

        uint32_t vals[3] = {0};
        assert(!flipper_format_stream_read_value_line(
            s, "Key", FlipperStreamValueUint32, vals, 3, false));
    }
}

int main(void) {
    test_formats_and_whitespace();
    test_chunk_boundary_splits();
    test_512_raw_timings_and_io_counts();
    test_errors_and_cursor_positions();
    printf("flipper_format_chunked_scan tests passed\n");
    return 0;
}
