#include <lfrfid/lfrfid_raw_file.h>
#include <toolbox/stream/file_stream.h>

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TEST_LFRFID_RAW_MAGIC           0x4C464952U
#define TEST_LFRFID_RAW_VERSION         1U
#define TEST_LFRFID_RAW_MAX_BUFFER_SIZE (16U * 1024U)

typedef struct {
    uint32_t magic;
    uint32_t version;
    float frequency;
    float duty_cycle;
    uint32_t max_buffer_size;
} TestRawHeader;

struct Storage {
    uint8_t data[64];
    size_t size;
    size_t pos;
    size_t write_calls;
};

struct Stream {
    Storage* storage;
};

/* --- Allocation spy (via stubs/core/memmgr.h) --- */

static size_t g_alloc_calls = 0;
static size_t g_last_alloc_size = 0;
static bool g_fail_next_alloc = false;

void* test_lfrfid_malloc(size_t size) {
    g_alloc_calls++;
    g_last_alloc_size = size;
    if(g_fail_next_alloc) {
        g_fail_next_alloc = false;
        return NULL;
    }
    return calloc(1, size);
}

static void reset_alloc_spy(void) {
    g_alloc_calls = 0;
    g_last_alloc_size = 0;
    g_fail_next_alloc = false;
}

/* --- Stream stubs --- */

Stream* file_stream_alloc(Storage* storage) {
    Stream* stream = calloc(1, sizeof(Stream));
    assert(stream != NULL);
    stream->storage = storage;
    return stream;
}

void stream_free(Stream* stream) {
    free(stream);
}

bool file_stream_open(
    Stream* stream,
    const char* path,
    FS_AccessMode access_mode,
    FS_OpenMode open_mode) {
    (void)path;
    (void)access_mode;
    (void)open_mode;
    if(!stream || !stream->storage) {
        return false;
    }
    stream->storage->pos = 0;
    return true;
}

size_t stream_read(Stream* stream, uint8_t* data, size_t size) {
    Storage* st = stream->storage;
    if(st->pos >= st->size) {
        return 0;
    }
    size_t avail = st->size - st->pos;
    size_t to_copy = size < avail ? size : avail;
    memcpy(data, st->data + st->pos, to_copy);
    st->pos += to_copy;
    return to_copy;
}

size_t stream_write(Stream* stream, const uint8_t* data, size_t size) {
    Storage* st = stream->storage;
    st->write_calls++;
    if(st->pos + size > sizeof(st->data)) {
        return 0;
    }
    memcpy(st->data + st->pos, data, size);
    st->pos += size;
    if(st->pos > st->size) {
        st->size = st->pos;
    }
    return size;
}

bool stream_eof(Stream* stream) {
    return stream->storage->pos >= stream->storage->size;
}

bool stream_seek(Stream* stream, int32_t offset, StreamOffset offset_type) {
    Storage* st = stream->storage;
    if(offset_type == StreamOffsetFromStart && offset >= 0 && (size_t)offset <= st->size) {
        st->pos = (size_t)offset;
        return true;
    }
    return false;
}

static void load_header(Storage* st, const TestRawHeader* hdr) {
    memset(st, 0, sizeof(*st));
    memcpy(st->data, hdr, sizeof(*hdr));
    st->size = sizeof(*hdr);
    st->pos = 0;
}

/* --- Tests --- */

static void test_valid_header_2048(void) {
    Storage st;
    TestRawHeader hdr = {
        .magic = TEST_LFRFID_RAW_MAGIC,
        .version = TEST_LFRFID_RAW_VERSION,
        .frequency = 125000.0f,
        .duty_cycle = 0.5f,
        .max_buffer_size = 2048U,
    };
    load_header(&st, &hdr);

    LFRFIDRawFile* file = lfrfid_raw_file_alloc(&st);
    reset_alloc_spy();

    float freq = 0.0f;
    float duty = 0.0f;
    bool ok = lfrfid_raw_file_read_header(file, &freq, &duty);
    assert(ok);
    assert(g_alloc_calls == 1);
    assert(g_last_alloc_size == 2048U);
    assert(freq == 125000.0f);
    assert(duty == 0.5f);

    lfrfid_raw_file_free(file);
}

static void test_valid_header_at_max_bound(void) {
    Storage st;
    TestRawHeader hdr = {
        .magic = TEST_LFRFID_RAW_MAGIC,
        .version = TEST_LFRFID_RAW_VERSION,
        .frequency = 134200.0f,
        .duty_cycle = 0.45f,
        .max_buffer_size = TEST_LFRFID_RAW_MAX_BUFFER_SIZE,
    };
    load_header(&st, &hdr);

    LFRFIDRawFile* file = lfrfid_raw_file_alloc(&st);
    reset_alloc_spy();

    float freq = 0.0f;
    float duty = 0.0f;
    bool ok = lfrfid_raw_file_read_header(file, &freq, &duty);
    assert(ok);
    assert(g_alloc_calls == 1);
    assert(g_last_alloc_size == TEST_LFRFID_RAW_MAX_BUFFER_SIZE);
    assert(freq == 134200.0f);
    assert(duty == 0.45f);

    lfrfid_raw_file_free(file);
}

static void test_reject_invalid_max_buffer_size(uint32_t bad_size) {
    Storage st;
    TestRawHeader hdr = {
        .magic = TEST_LFRFID_RAW_MAGIC,
        .version = TEST_LFRFID_RAW_VERSION,
        .frequency = 125000.0f,
        .duty_cycle = 0.5f,
        .max_buffer_size = bad_size,
    };
    load_header(&st, &hdr);

    LFRFIDRawFile* file = lfrfid_raw_file_alloc(&st);
    reset_alloc_spy();

    float freq = -1.0f;
    float duty = -1.0f;
    bool ok = lfrfid_raw_file_read_header(file, &freq, &duty);
    assert(!ok);
    assert(g_alloc_calls == 0);
    assert(freq == -1.0f);
    assert(duty == -1.0f);

    lfrfid_raw_file_free(file);
}

static void test_reject_bad_magic_version_and_truncated(void) {
    Storage st;
    TestRawHeader bad_magic = {
        .magic = 0xDEADBEEFU,
        .version = TEST_LFRFID_RAW_VERSION,
        .frequency = 125000.0f,
        .duty_cycle = 0.5f,
        .max_buffer_size = 2048U,
    };
    load_header(&st, &bad_magic);
    LFRFIDRawFile* file = lfrfid_raw_file_alloc(&st);
    reset_alloc_spy();
    float freq = 0.0f;
    float duty = 0.0f;
    assert(!lfrfid_raw_file_read_header(file, &freq, &duty));
    assert(g_alloc_calls == 0);

    TestRawHeader bad_version = {
        .magic = TEST_LFRFID_RAW_MAGIC,
        .version = 2U,
        .frequency = 125000.0f,
        .duty_cycle = 0.5f,
        .max_buffer_size = 2048U,
    };
    load_header(&st, &bad_version);
    reset_alloc_spy();
    assert(!lfrfid_raw_file_read_header(file, &freq, &duty));
    assert(g_alloc_calls == 0);

    /* Truncated header (fewer than 20 bytes) */
    memset(&st, 0, sizeof(st));
    st.size = sizeof(TestRawHeader) - 1;
    reset_alloc_spy();
    assert(!lfrfid_raw_file_read_header(file, &freq, &duty));
    assert(g_alloc_calls == 0);

    lfrfid_raw_file_free(file);
}

static void test_reread_header_frees_previous_buffer_without_leak(void) {
    Storage st;
    TestRawHeader hdr1 = {
        .magic = TEST_LFRFID_RAW_MAGIC,
        .version = TEST_LFRFID_RAW_VERSION,
        .frequency = 125000.0f,
        .duty_cycle = 0.5f,
        .max_buffer_size = 2048U,
    };
    load_header(&st, &hdr1);

    LFRFIDRawFile* file = lfrfid_raw_file_alloc(&st);
    reset_alloc_spy();

    float freq = 0.0f;
    float duty = 0.0f;
    assert(lfrfid_raw_file_read_header(file, &freq, &duty));
    assert(g_alloc_calls == 1);
    assert(g_last_alloc_size == 2048U);

    TestRawHeader hdr2 = {
        .magic = TEST_LFRFID_RAW_MAGIC,
        .version = TEST_LFRFID_RAW_VERSION,
        .frequency = 134200.0f,
        .duty_cycle = 0.25f,
        .max_buffer_size = 4096U,
    };
    load_header(&st, &hdr2);
    reset_alloc_spy();

    assert(lfrfid_raw_file_read_header(file, &freq, &duty));
    assert(g_alloc_calls == 1);
    assert(g_last_alloc_size == 4096U);
    assert(freq == 134200.0f);
    assert(duty == 0.25f);

    /* ASan/LSan verifies the first 2048-byte buffer was freed. */
    lfrfid_raw_file_free(file);
}

static void test_alloc_failure_returns_false_cleanly(void) {
    Storage st;
    TestRawHeader hdr = {
        .magic = TEST_LFRFID_RAW_MAGIC,
        .version = TEST_LFRFID_RAW_VERSION,
        .frequency = 125000.0f,
        .duty_cycle = 0.5f,
        .max_buffer_size = 2048U,
    };
    load_header(&st, &hdr);

    LFRFIDRawFile* file = lfrfid_raw_file_alloc(&st);
    reset_alloc_spy();
    g_fail_next_alloc = true;

    float freq = -1.0f;
    float duty = -1.0f;
    assert(!lfrfid_raw_file_read_header(file, &freq, &duty));
    assert(g_alloc_calls == 1);
    assert(freq == -1.0f);
    assert(duty == -1.0f);

    lfrfid_raw_file_free(file);
}

static void test_write_header_bounds(void) {
    Storage st;
    memset(&st, 0, sizeof(st));
    LFRFIDRawFile* file = lfrfid_raw_file_alloc(&st);

    assert(!lfrfid_raw_file_write_header(file, 125000.0f, 0.5f, 0U));
    assert(st.write_calls == 0);

    assert(!lfrfid_raw_file_write_header(
        file, 125000.0f, 0.5f, TEST_LFRFID_RAW_MAX_BUFFER_SIZE + 1U));
    assert(st.write_calls == 0);

    assert(!lfrfid_raw_file_write_header(file, 125000.0f, 0.5f, 0x00100000U));
    assert(st.write_calls == 0);

    assert(lfrfid_raw_file_write_header(file, 125000.0f, 0.5f, 2048U));
    assert(st.write_calls == 1);

    /* Read back the written header */
    st.pos = 0;
    reset_alloc_spy();
    float freq = 0.0f;
    float duty = 0.0f;
    assert(lfrfid_raw_file_read_header(file, &freq, &duty));
    assert(g_alloc_calls == 1);
    assert(g_last_alloc_size == 2048U);
    assert(freq == 125000.0f);
    assert(duty == 0.5f);

    /* Also verify exact upper bound write succeeds */
    memset(&st, 0, sizeof(st));
    assert(lfrfid_raw_file_write_header(file, 125000.0f, 0.5f, TEST_LFRFID_RAW_MAX_BUFFER_SIZE));
    assert(st.write_calls == 1);

    lfrfid_raw_file_free(file);
}

int main(void) {
    test_valid_header_2048();
    test_valid_header_at_max_bound();
    test_reject_invalid_max_buffer_size(0U);
    test_reject_invalid_max_buffer_size(TEST_LFRFID_RAW_MAX_BUFFER_SIZE + 1U);
    test_reject_invalid_max_buffer_size(0x00100000U);
    test_reject_invalid_max_buffer_size(0xFFFFFFFFU);
    test_reject_bad_magic_version_and_truncated();
    test_reread_header_frees_previous_buffer_without_leak();
    test_alloc_failure_returns_false_cleanly();
    test_write_header_bounds();
    puts("lfrfid_raw_file: all tests passed");
    return 0;
}
