// Runs the worker's thread function on this thread. Whenever it has nothing
// left to do it waits for its flags, and that is where the scripted module
// (g_step) gets its turn: it looks at what the worker sent and answers.
#include "expansion_worker.c"

/* ---- Mock Furi ---- */

struct FuriThread {
    FuriThreadCallback callback;
    void* context;
};
struct FuriMutex {
    bool locked;
};
struct FuriSemaphore {
    uint32_t count, max;
};
struct FuriMessageQueue {
    uint8_t item[16];
    uint32_t size;
    bool full;
};
struct FuriStreamBuffer {
    size_t capacity, len;
    uint8_t data[];
};

static uint32_t g_flags = 0;
static bool (*g_step)(ExpansionWorker* worker) = NULL;
static ExpansionWorker* g_worker = NULL;
static size_t g_free_block = 100000;
static FuriThreadPriority g_priority;
static void (*g_other_thread)(void) = NULL;

FuriThread* furi_thread_alloc_ex(const char* n, uint32_t stack, FuriThreadCallback cb, void* ctx) {
    UNUSED(n);
    UNUSED(stack);
    FuriThread* thread = malloc(sizeof(*thread));
    *thread = (FuriThread){cb, ctx};
    return thread;
}
void furi_thread_free(FuriThread* thread) {
    free(thread);
}
void furi_thread_start(FuriThread* thread) {
    thread->callback(thread->context);
}
bool furi_thread_join(FuriThread* thread) {
    UNUSED(thread);
    return true;
}
void furi_thread_set_priority(FuriThread* thread, FuriThreadPriority priority) {
    UNUSED(thread);
    g_priority = priority;
}
void furi_thread_set_current_priority(FuriThreadPriority priority) {
    g_priority = priority;
}
// What another thread does as soon as this one lets it run
void furi_thread_yield(void) {
    void (*other)(void) = g_other_thread;
    g_other_thread = NULL;
    if(other) other();
}
FuriThreadId furi_thread_get_id(FuriThread* thread) {
    return thread;
}
uint32_t furi_thread_flags_set(FuriThreadId id, uint32_t flags) {
    UNUSED(id);
    return g_flags |= flags;
}
uint32_t furi_thread_flags_wait(uint32_t mask, uint32_t options, uint32_t timeout) {
    UNUSED(options);
    UNUSED(timeout);
    // The module stopping its script is how a test ends
    if(!(g_flags & mask) && !g_step(g_worker)) g_flags |= ExpansionWorkerFlagStop;
    const uint32_t flags = g_flags & mask;
    g_flags &= ~mask;
    return flags ? flags : (uint32_t)FuriFlagErrorTimeout;
}

FuriMutex* furi_mutex_alloc(FuriMutexType type) {
    UNUSED(type);
    return calloc(1, sizeof(FuriMutex));
}
void furi_mutex_free(FuriMutex* mutex) {
    free(mutex);
}
FuriStatus furi_mutex_acquire(FuriMutex* mutex, uint32_t timeout) {
    UNUSED(timeout);
    assert(!mutex->locked);
    mutex->locked = true;
    return FuriStatusOk;
}
FuriStatus furi_mutex_release(FuriMutex* mutex) {
    assert(mutex->locked);
    mutex->locked = false;
    return FuriStatusOk;
}

FuriSemaphore* furi_semaphore_alloc(uint32_t max, uint32_t initial) {
    FuriSemaphore* semaphore = malloc(sizeof(*semaphore));
    *semaphore = (FuriSemaphore){initial, max};
    return semaphore;
}
void furi_semaphore_free(FuriSemaphore* semaphore) {
    free(semaphore);
}
FuriStatus furi_semaphore_acquire(FuriSemaphore* semaphore, uint32_t timeout) {
    // There is one thread: waiting here would be a deadlock on the device
    assert(semaphore->count || !timeout);
    if(!semaphore->count) return FuriStatusErrorResource;
    semaphore->count--;
    return FuriStatusOk;
}
FuriStatus furi_semaphore_release(FuriSemaphore* semaphore) {
    // Nothing may give back what it doesn't hold
    assert(semaphore->count < semaphore->max);
    semaphore->count++;
    return FuriStatusOk;
}

FuriMessageQueue* furi_message_queue_alloc(uint32_t count, uint32_t size) {
    FuriMessageQueue* queue = calloc(1, sizeof(*queue));
    assert(count == 1 && size <= sizeof(queue->item));
    queue->size = size;
    return queue;
}
void furi_message_queue_free(FuriMessageQueue* queue) {
    free(queue);
}
FuriStatus furi_message_queue_put(FuriMessageQueue* queue, const void* message, uint32_t timeout) {
    UNUSED(timeout);
    if(queue->full) return FuriStatusErrorResource;
    memcpy(queue->item, message, queue->size);
    queue->full = true;
    return FuriStatusOk;
}
FuriStatus furi_message_queue_get(FuriMessageQueue* queue, void* message, uint32_t timeout) {
    UNUSED(timeout);
    if(!queue->full) return FuriStatusErrorResource;
    memcpy(message, queue->item, queue->size);
    queue->full = false;
    return FuriStatusOk;
}

FuriStreamBuffer* furi_stream_buffer_alloc(size_t size, size_t trigger) {
    UNUSED(trigger);
    FuriStreamBuffer* buffer = calloc(1, sizeof(*buffer) + size);
    buffer->capacity = size;
    return buffer;
}
void furi_stream_buffer_free(FuriStreamBuffer* buffer) {
    free(buffer);
}
size_t
    furi_stream_buffer_send(FuriStreamBuffer* buffer, const void* data, size_t size, uint32_t t) {
    UNUSED(t);
    size = MIN(size, buffer->capacity - buffer->len);
    memcpy(buffer->data + buffer->len, data, size);
    buffer->len += size;
    return size;
}
size_t furi_stream_buffer_receive(FuriStreamBuffer* buffer, void* data, size_t size, uint32_t t) {
    UNUSED(t);
    size = MIN(size, buffer->len);
    memcpy(data, buffer->data, size);
    buffer->len -= size;
    memmove(buffer->data, buffer->data + size, buffer->len);
    return size;
}

static uint32_t g_tick = 0;
uint32_t furi_get_tick(void) {
    return g_tick;
}
uint32_t furi_ms_to_ticks(uint32_t ms) {
    return ms;
}
void* furi_record_open(const char* name) {
    UNUSED(name);
    return &g_flags;
}
void furi_record_close(const char* name) {
    UNUSED(name);
}
size_t memmgr_heap_get_max_free_block(void) {
    return g_free_block;
}
void power_enable_otg(Power* power, bool enable) {
    UNUSED(power);
    UNUSED(enable);
}

/* ---- Mock RPC: only opens and closes ---- */

static RpcSendBytesCallback g_rpc_send = NULL;

RpcSession* rpc_session_open(Rpc* rpc, RpcOwner owner) {
    UNUSED(owner);
    return (RpcSession*)rpc;
}
void rpc_session_close(RpcSession* session) {
    UNUSED(session);
}
void rpc_session_set_context(RpcSession* session, void* context) {
    UNUSED(session);
    UNUSED(context);
}
void rpc_session_set_send_bytes_callback(RpcSession* session, RpcSendBytesCallback callback) {
    UNUSED(session);
    g_rpc_send = callback;
}
size_t rpc_session_feed(RpcSession* session, const uint8_t* bytes, size_t size, uint32_t timeout) {
    UNUSED(session);
    UNUSED(bytes);
    UNUSED(timeout);
    return size;
}

/* ---- Mock UART: frames that the worker sent, bytes that it receives ---- */

#define MAX_FRAMES (128)

static ExpansionFrame g_sent[MAX_FRAMES];
static size_t g_sent_count = 0;
static size_t g_sent_seen = 0;
static uint8_t g_dma[1024];
static size_t g_dma_len = 0;
static FuriHalSerialDmaRxCallback g_rx_callback = NULL;
static void* g_rx_context = NULL;
static uint32_t g_baud = 0;

FuriHalSerialHandle* furi_hal_serial_control_acquire(FuriHalSerialId serial_id) {
    UNUSED(serial_id);
    return (FuriHalSerialHandle*)g_dma;
}
void furi_hal_serial_control_release(FuriHalSerialHandle* handle) {
    UNUSED(handle);
}
void furi_hal_serial_init(FuriHalSerialHandle* handle, uint32_t baud) {
    UNUSED(handle);
    g_baud = baud;
}
bool furi_hal_serial_is_baud_rate_supported(FuriHalSerialHandle* handle, uint32_t baud) {
    UNUSED(handle);
    return baud <= 2000000;
}
void furi_hal_serial_set_br(FuriHalSerialHandle* handle, uint32_t baud) {
    UNUSED(handle);
    g_baud = baud;
}
void furi_hal_serial_dma_rx_start(
    FuriHalSerialHandle* handle,
    FuriHalSerialDmaRxCallback callback,
    void* context,
    bool report_errors) {
    UNUSED(handle);
    UNUSED(report_errors);
    g_rx_callback = callback;
    g_rx_context = context;
}
void furi_hal_serial_dma_rx_stop(FuriHalSerialHandle* handle) {
    UNUSED(handle);
}
size_t furi_hal_serial_dma_rx(FuriHalSerialHandle* handle, uint8_t* data, size_t len) {
    UNUSED(handle);
    len = MIN(len, g_dma_len);
    memcpy(data, g_dma, len);
    g_dma_len -= len;
    memmove(g_dma, g_dma + len, g_dma_len);
    return len;
}

typedef struct {
    const uint8_t* data;
    size_t size;
} Reader;

static size_t read_bytes(uint8_t* data, size_t size, void* context) {
    Reader* reader = context;
    assert(size <= reader->size);
    memcpy(data, reader->data, size);
    reader->data += size;
    reader->size -= size;
    return size;
}

bool furi_hal_serial_dma_tx(
    FuriHalSerialHandle* handle,
    const uint8_t* buffer,
    size_t buffer_size,
    bool wait_complete) {
    UNUSED(handle);
    UNUSED(wait_complete);
    assert(g_sent_count < MAX_FRAMES);
    Reader reader = {buffer, buffer_size};
    ExpansionFrame* frame = &g_sent[g_sent_count++];
    assert(expansion_protocol_decode(frame, read_bytes, &reader) == ExpansionProtocolStatusOk);
    assert(reader.size == 0);
    return true;
}

static size_t to_dma(const uint8_t* data, size_t size, void* context) {
    UNUSED(context);
    assert(g_dma_len + size <= sizeof(g_dma));
    memcpy(g_dma + g_dma_len, data, size);
    g_dma_len += size;
    return size;
}

static void module_send(const ExpansionFrame* frame) {
    assert(expansion_protocol_encode(frame, to_dma, NULL) == ExpansionProtocolStatusOk);
    g_rx_callback((FuriHalSerialHandle*)g_dma, FuriHalSerialRxEventData, g_dma_len, g_rx_context);
}

static void module_status(ExpansionFrameError error) {
    module_send(
        &(ExpansionFrame){.header.type = ExpansionFrameTypeStatus, .content.status.error = error});
}

static void module_chunk(
    uint16_t job_id,
    uint8_t task_type,
    uint8_t flags,
    uint16_t seq,
    uint16_t total,
    uint8_t fill,
    uint8_t len) {
    ExpansionFrame frame = {
        .header.type = ExpansionFrameTypeCoproc,
        .content.coproc =
            {.job_id = job_id,
             .task_type = task_type,
             .flags = flags | (seq == 0 ? ExpansionFrameCoprocFlagFirst : 0) |
                      (seq + 1 == total ? ExpansionFrameCoprocFlagLast : 0),
             .chunk_seq = seq,
             .chunk_total = total,
             .payload_len = len},
    };
    memset(frame.content.coproc.payload, fill, len);
    module_send(&frame);
}

// The next frame that the worker sent and the module hasn't looked at
static const ExpansionFrame* module_receive(void) {
    return g_sent_seen < g_sent_count ? &g_sent[g_sent_seen++] : NULL;
}

static void module_expect_status(ExpansionFrameError error) {
    const ExpansionFrame* frame = module_receive();
    assert(frame && frame->header.type == ExpansionFrameTypeStatus);
    assert(frame->content.status.error == error);
}

/* ---- Mock coproc service ---- */

static size_t g_messages = 0;
static ExpansionCoprocMessage g_message;
static uint8_t g_message_data[EXPANSION_WORKER_COPROC_MAX_MESSAGE_SIZE];

void expansion_coproc_dispatch(const ExpansionCoprocMessage* message) {
    g_messages++;
    g_message = *message;
    assert(message->data_size <= sizeof(g_message_data));
    memcpy(g_message_data, message->data, message->data_size);
}

/* ---- Running a script ---- */

typedef bool (*Step)(ExpansionWorker* worker);

static Step g_script = NULL;
static size_t g_step_no = 0;

static bool run_step(ExpansionWorker* worker) {
    // Heartbeat, baud rate, status: then the script has the link to itself
    if(g_step_no == 0) {
        const ExpansionFrame* frame = module_receive();
        assert(frame && frame->header.type == ExpansionFrameTypeHeartbeat);
        module_send(&(ExpansionFrame){
            .header.type = ExpansionFrameTypeBaudRate, .content.baud_rate.baud = 2000000});
        g_step_no = 1;
        return true;
    }
    if(g_step_no == 1) {
        module_expect_status(ExpansionFrameErrorNone);
        assert(g_baud == 2000000);
        g_step_no = 2;
    }
    return g_script(worker);
}

static size_t g_exits = 0;

static void worker_callback(void* context, ExpansionWorkerCallbackReason reason) {
    UNUSED(context);
    if(reason == ExpansionWorkerCallbackReasonExit) g_exits++;
}

// Returns whether the link was still up when the script ended
static bool run(Step script) {
    g_flags = 0;
    g_sent_count = g_sent_seen = g_dma_len = g_step_no = g_exits = g_messages = 0;
    g_free_block = 100000;
    expansion_coproc_event_mask = 0;
    g_script = script;
    g_step = run_step;
    g_worker = expansion_worker_alloc(FuriHalSerialIdUsart);
    expansion_worker_set_callback(g_worker, worker_callback, NULL);
    expansion_worker_start(g_worker);
    expansion_worker_free(g_worker);
    return g_exits == 0;
}

#define SCRIPT_BEGIN   \
    static int at = 0; \
    switch(at) {       \
    case 0:
// Lets the worker run until it has nothing left to do
#define YIELD          \
    do {               \
        at = __LINE__; \
        return true;   \
    case __LINE__:;    \
    } while(0)
#define SCRIPT_END \
    }              \
    at = 0;        \
    return false;

/* ---- Tests ---- */

static uint8_t g_input[EXPANSION_WORKER_COPROC_MAX_MESSAGE_SIZE];
static ExpansionCoprocTxRequest g_req;

static void start_job(ExpansionWorker* worker, uint16_t job_id, size_t size, uint8_t window) {
    if(g_req.done) furi_semaphore_free(g_req.done);
    g_req = (ExpansionCoprocTxRequest){
        .job_id = job_id,
        .task_type = 0,
        .data = g_input,
        .data_size = size,
        .window = window,
        .done = furi_semaphore_alloc(1, 0),
    };
    assert(expansion_worker_coproc_enqueue(worker, &g_req));
}

// Takes what is there of a job, checks it and returns the number of chunks
static size_t expect_chunks(uint16_t job_id, size_t first, size_t size) {
    size_t count = 0;
    const ExpansionFrame* frame;
    const size_t total = expansion_worker_coproc_chunks(size);
    while((frame = module_receive())) {
        const ExpansionFrameCoproc* chunk = &frame->content.coproc;
        const size_t seq = first + count++;
        const size_t offset = seq * EXPANSION_PROTOCOL_COPROC_MAX_PAYLOAD_SIZE;
        assert(frame->header.type == ExpansionFrameTypeCoproc);
        assert(chunk->job_id == job_id && chunk->chunk_seq == seq && chunk->chunk_total == total);
        assert(chunk->flags & ExpansionFrameCoprocFlagRequest);
        assert(!(chunk->flags & ExpansionFrameCoprocFlagFirst) == (seq != 0));
        assert(!(chunk->flags & ExpansionFrameCoprocFlagLast) == (seq + 1 != total));
        assert(
            chunk->flags >> EXPANSION_PROTOCOL_COPROC_WINDOW_SHIFT ==
            EXPANSION_WORKER_COPROC_RX_WINDOW);
        assert(chunk->payload_len == MIN(size - offset, sizeof(chunk->payload)));
        assert(!memcmp(chunk->payload, g_input + offset, chunk->payload_len));
    }
    return count;
}

static bool script_window(ExpansionWorker* worker) {
    static size_t i, got;
    SCRIPT_BEGIN
    // 20 chunks: 8, 8, 4, as more than 8 at once is too much for our own ring
    start_job(worker, 5, 20 * 56, 200);
    YIELD;
    for(got = 0; got < 16; got += 8) {
        assert(expect_chunks(5, got, 20 * 56) == 8);
        for(i = 0; i < 8; i++) {
            assert(!g_req.done->count);
            module_status(ExpansionFrameErrorNone);
            YIELD;
            // Nothing new until all of the burst is confirmed
            if(i < 7) assert(g_sent_seen == g_sent_count);
        }
    }
    assert(expect_chunks(5, 16, 20 * 56) == 4);
    // All four at once, as they arrive when this thread was kept waiting
    for(i = 0; i < 4; i++) {
        module_status(ExpansionFrameErrorNone);
    }
    YIELD;
    assert(g_req.done->count == 1 && g_req.success);

    // A window of 1 is the version 1 protocol; an empty job takes a chunk too
    start_job(worker, 6, 57, 1);
    YIELD;
    assert(expect_chunks(6, 0, 57) == 1);
    module_status(ExpansionFrameErrorNone);
    YIELD;
    assert(expect_chunks(6, 1, 57) == 1);
    module_status(ExpansionFrameErrorNone);
    YIELD;
    assert(g_req.success);
    start_job(worker, 7, 0, 8);
    YIELD;
    assert(expect_chunks(7, 0, 0) == 1);
    module_status(ExpansionFrameErrorNone);
    YIELD;
    assert(g_req.success && worker->tx_semaphore->count == 1);
    SCRIPT_END
}

static bool script_refused(ExpansionWorker* worker) {
    SCRIPT_BEGIN
    start_job(worker, 5, 20 * 56, 8);
    YIELD;
    assert(expect_chunks(5, 0, 20 * 56) == 8);
    for(size_t i = 0; i < 8; i++) {
        module_status(i < 3 ? ExpansionFrameErrorNone : ExpansionFrameErrorUnknown);
    }
    YIELD;
    // The job ends there, and the link goes on with the next one
    assert(g_req.done->count == 1 && !g_req.success);
    assert(g_sent_seen == g_sent_count && worker->tx_semaphore->count == 1);
    start_job(worker, 6, 10, 8);
    YIELD;
    assert(expect_chunks(6, 0, 10) == 1);
    module_status(ExpansionFrameErrorNone);
    YIELD;
    assert(g_req.success);
    SCRIPT_END
}

static bool script_cancel(ExpansionWorker* worker) {
    SCRIPT_BEGIN
    start_job(worker, 5, 20 * 56, 8);
    YIELD;
    assert(expect_chunks(5, 0, 20 * 56) == 8);
    module_status(ExpansionFrameErrorNone);
    YIELD;
    // The caller gives up within a burst. The next job uses the same request
    // address, as it does on the caller's stack.
    expansion_worker_coproc_cancel(worker, &g_req);
    start_job(worker, 6, 10 * 56, 8);
    YIELD;
    assert(g_sent_seen == g_sent_count);
    for(size_t i = 0; i < 7; i++) {
        module_status(ExpansionFrameErrorNone);
    }
    YIELD;
    assert(expect_chunks(6, 0, 10 * 56) == 8);
    assert(!g_req.done->count);
    for(size_t i = 0; i < 8; i++) {
        module_status(ExpansionFrameErrorNone);
    }
    YIELD;
    assert(expect_chunks(6, 8, 10 * 56) == 2);
    module_status(ExpansionFrameErrorNone);
    module_status(ExpansionFrameErrorNone);
    YIELD;
    assert(g_req.done->count == 1 && g_req.success);

    // One that is cancelled before it has begun never goes out
    worker->tx_semaphore->count = 0;
    start_job(worker, 7, 10, 8);
    YIELD;
    expansion_worker_coproc_cancel(worker, &g_req);
    worker->tx_semaphore->count = 1;
    assert(g_sent_seen == g_sent_count);
    SCRIPT_END
}

static void rpc_thread(void) {
    static uint8_t bytes[64];
    g_rpc_send(g_worker, bytes, sizeof(bytes));
}

static bool script_rpc(ExpansionWorker* worker) {
    static const ExpansionFrame* frame;
    static uint8_t bytes[64];
    SCRIPT_BEGIN
    module_send(&(ExpansionFrame){
        .header.type = ExpansionFrameTypeControl,
        .content.control.command = ExpansionFrameControlCommandStartRpc});
    YIELD;
    module_expect_status(ExpansionFrameErrorNone);

    // RPC's frame is on its way when a job comes: the job waits for the status
    g_rpc_send(worker, bytes, sizeof(bytes));
    frame = module_receive();
    assert(frame && frame->header.type == ExpansionFrameTypeData);
    start_job(worker, 5, 9 * 56, 8);
    YIELD;
    assert(g_sent_seen == g_sent_count);
    module_status(ExpansionFrameErrorNone);
    YIELD;
    // Its burst goes next, and RPC has to wait for that
    assert(expect_chunks(5, 0, 9 * 56) == 8);
    assert(worker->tx_semaphore->count == 0);
    for(size_t i = 0; i < 8; i++) {
        module_status(ExpansionFrameErrorNone);
    }
    YIELD;
    assert(expect_chunks(5, 8, 9 * 56) == 1);
    module_status(ExpansionFrameErrorNone);
    YIELD;
    assert(g_req.success && worker->tx_semaphore->count == 1);
    g_rpc_send(worker, bytes, sizeof(bytes));
    frame = module_receive();
    assert(frame && frame->header.type == ExpansionFrameTypeData);
    module_status(ExpansionFrameErrorNone);
    YIELD;
    assert(worker->tx_semaphore->count == 1);

    // RPC's thread that waits during a burst comes next, and not the next burst
    start_job(worker, 6, 9 * 56, 8);
    YIELD;
    assert(expect_chunks(6, 0, 9 * 56) == 8);
    for(size_t i = 0; i < 8; i++) {
        module_status(ExpansionFrameErrorNone);
    }
    g_other_thread = rpc_thread;
    YIELD;
    frame = module_receive();
    assert(frame && frame->header.type == ExpansionFrameTypeData);
    assert(g_sent_seen == g_sent_count);
    module_status(ExpansionFrameErrorNone);
    YIELD;
    assert(expect_chunks(6, 8, 9 * 56) == 1);
    module_status(ExpansionFrameErrorNone);
    YIELD;
    assert(g_req.success && worker->tx_semaphore->count == 1);

    // A refused RPC frame still takes the link down
    g_rpc_send(worker, bytes, sizeof(bytes));
    module_status(ExpansionFrameErrorUnknown);
    YIELD;
    assert(false && "the link should be down");
    SCRIPT_END
}

static bool script_receive(ExpansionWorker* worker) {
    static uint16_t seq;
    SCRIPT_BEGIN
    // The biggest result, in bursts of as many chunks as the worker asks for
    for(seq = 0; seq < 74; seq++) {
        module_chunk(9, 1, 0, seq, 74, seq, seq == 73 ? 8 : 56);
        if(seq % EXPANSION_WORKER_COPROC_RX_WINDOW == EXPANSION_WORKER_COPROC_RX_WINDOW - 1 ||
           seq == 73) {
            YIELD;
            for(uint16_t i = 0; i <= seq % EXPANSION_WORKER_COPROC_RX_WINDOW; i++) {
                module_expect_status(ExpansionFrameErrorNone);
            }
        }
    }
    assert(g_messages == 1 && g_message.job_id == 9 && g_message.task_type == 1);
    assert(!g_message.is_event && !g_message.is_error && g_message.data_size == 4096);
    for(size_t i = 0; i < 4096; i++) {
        assert(g_message_data[i] == i / 56);
    }
    assert(!worker->coproc_rx_buf);

    // Too big, no memory for it, out of order, not begun: refused, link stays
    module_chunk(10, 1, 0, 0, 75, 0, 56);
    YIELD;
    module_expect_status(ExpansionFrameErrorUnknown);
    g_free_block = 600;
    module_chunk(11, 1, 0, 0, 2, 0, 56);
    YIELD;
    module_expect_status(ExpansionFrameErrorUnknown);
    g_free_block = 100000;
    module_chunk(12, 1, 0, 0, 3, 0, 56);
    module_chunk(12, 1, 0, 2, 3, 0, 1);
    module_chunk(12, 1, 0, 1, 3, 0, 56);
    YIELD;
    module_expect_status(ExpansionFrameErrorNone);
    module_expect_status(ExpansionFrameErrorUnknown);
    module_expect_status(ExpansionFrameErrorUnknown);
    // More data than the announced chunks can hold is out of order too
    module_chunk(13, 1, ExpansionFrameCoprocFlagError, 0, 1, 0, 0);
    YIELD;
    module_expect_status(ExpansionFrameErrorNone);
    assert(g_messages == 2 && g_message.is_error && !g_message.data_size);
    // One that is left unfinished is dropped with the link
    module_chunk(14, 1, 0, 0, 2, 0, 56);
    YIELD;
    module_expect_status(ExpansionFrameErrorNone);
    assert(worker->coproc_rx_buf);
    SCRIPT_END
}

static bool script_events(ExpansionWorker* worker) {
    UNUSED(worker);
    SCRIPT_BEGIN
    module_chunk(1, 4, ExpansionFrameCoprocFlagRequest, 0, 1, 7, 6);
    module_chunk(2, 200, ExpansionFrameCoprocFlagRequest, 0, 1, 7, 6);
    YIELD;
    module_expect_status(ExpansionFrameErrorUnknown);
    module_expect_status(ExpansionFrameErrorUnknown);
    assert(!g_messages);
    expansion_coproc_event_mask = 1 << 4;
    module_chunk(3, 4, ExpansionFrameCoprocFlagRequest, 0, 1, 7, 6);
    YIELD;
    module_expect_status(ExpansionFrameErrorNone);
    assert(g_messages == 1 && g_message.is_event && g_message.task_type == 4);
    assert(g_message.data_size == 6 && g_message_data[5] == 7);
    SCRIPT_END
}

static bool script_priority(ExpansionWorker* worker) {
    static const ExpansionFrame heartbeat = {.header.type = ExpansionFrameTypeHeartbeat};
    SCRIPT_BEGIN
    // The screen alone doesn't slow a busy app down
    assert(g_priority == FuriThreadPriorityLow);
    module_send(&heartbeat);
    YIELD;
    assert(g_priority == FuriThreadPriorityLow);

    // With a job, a busy app doesn't take the link down
    start_job(worker, 5, 10, 8);
    YIELD;
    assert(g_priority == FuriThreadPriorityNormal);
    module_status(ExpansionFrameErrorNone);
    YIELD;
    g_tick += EXPANSION_WORKER_COPROC_PRIORITY_MS - 1;
    module_send(&heartbeat);
    YIELD;
    assert(g_priority == FuriThreadPriorityNormal);
    // The time counts from the last frame of a job or an event
    module_chunk(5, 1, 0, 0, 1, 0, 1);
    YIELD;
    g_tick += EXPANSION_WORKER_COPROC_PRIORITY_MS - 1;
    module_send(&heartbeat);
    YIELD;
    assert(g_priority == FuriThreadPriorityNormal);
    g_tick++;
    module_send(&heartbeat);
    YIELD;
    assert(g_priority == FuriThreadPriorityLow);

    expansion_coproc_event_mask = 1 << 4;
    module_chunk(6, 4, ExpansionFrameCoprocFlagRequest, 0, 1, 7, 6);
    YIELD;
    assert(g_priority == FuriThreadPriorityNormal);
    SCRIPT_END
}

static bool script_link_lost(ExpansionWorker* worker) {
    SCRIPT_BEGIN
    start_job(worker, 5, 20 * 56, 8);
    YIELD;
    assert(expect_chunks(5, 0, 20 * 56) == 8);
    SCRIPT_END
}

int main(void) {
    for(size_t i = 0; i < sizeof(g_input); i++) {
        g_input[i] = i * 31 + i / 256;
    }

#define TEST(name, link)                      \
    do {                                      \
        assert(run(script_##name) == (link)); \
        printf("[PASS] " #name "\n");         \
    } while(0)
    TEST(window, true);
    TEST(refused, true);
    TEST(cancel, true);
    TEST(rpc, false);
    TEST(receive, true);
    TEST(events, true);
    TEST(priority, true);
    TEST(link_lost, true);
    // The caller of a job that was cut off isn't left waiting
    assert(g_req.done->count == 1 && !g_req.success);
    furi_semaphore_free(g_req.done);
    return 0;
}
