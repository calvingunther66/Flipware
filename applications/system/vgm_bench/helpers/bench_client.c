#include "bench_client.h"

#include <coproc/coproc.h>

#define JOB_SIZE_MAX    1024u
#define ANSWER_SIZE_MAX 4096u
// Most jobs take a few ms. Reading a long, quiet capture back is the slowest.
#define TIMEOUT_MS      1500u

struct BenchClient {
    Coproc* coproc;
    uint8_t job[JOB_SIZE_MAX];
    size_t job_size;
    uint8_t answer[ANSWER_SIZE_MAX];
    size_t answer_size;
    size_t at;
};

BenchClient* bench_client_alloc(void) {
    BenchClient* client = malloc(sizeof(BenchClient));
    client->coproc = furi_record_open(RECORD_COPROC);
    return client;
}

void bench_client_free(BenchClient* client) {
    furi_record_close(RECORD_COPROC);
    free(client);
}

const char* bench_client_problem(BenchClient* client) {
    if(!coproc_is_available(client->coproc)) {
        return "Attach the Video Game\nModule, then try again.";
    }
    if(!coproc_supports(client->coproc, CoprocTaskBench)) {
        return "The module needs newer\nFlipware VGM firmware.";
    }
    return NULL;
}

const char* bench_client_error(BenchLinkStatus status) {
    switch(status) {
    case BenchLinkOk:
        return "OK";
    case BenchLinkBusy:
        return "The module is busy.\nIs PulseView using it?";
    case BenchLinkBadRate:
        return "The module can't do\nthis speed here.";
    case BenchLinkNoMemory:
        return "The module has too\nlittle memory for this.";
    case BenchLinkLost:
        return "The module\ndoes not answer.";
    default:
        return "The module can't do\nthis with these settings.";
    }
}

void bench_client_begin(BenchClient* client, BenchLinkOp op) {
    client->job[0] = op;
    client->job_size = 1;
}

void bench_client_put(BenchClient* client, uint32_t value, uint8_t size) {
    bench_client_put_bytes(client, &value, size); // little-endian, like the link
}

void bench_client_put_bytes(BenchClient* client, const void* data, size_t size) {
    furi_check(client->job_size + size <= JOB_SIZE_MAX);
    memcpy(client->job + client->job_size, data, size);
    client->job_size += size;
}

BenchLinkStatus bench_client_send(BenchClient* client) {
    client->at = 1;
    client->answer_size = ANSWER_SIZE_MAX;
    const bool ok = coproc_run(
        client->coproc,
        CoprocTaskBench,
        client->job,
        client->job_size,
        client->answer,
        &client->answer_size,
        TIMEOUT_MS,
        NULL);
    if(!ok || !client->answer_size) {
        client->answer_size = 0;
        return BenchLinkLost;
    }
    return client->answer[0];
}

uint64_t bench_client_get(BenchClient* client, uint8_t size) {
    uint64_t value = 0;
    if(client->at + size <= client->answer_size) memcpy(&value, client->answer + client->at, size);
    client->at += size;
    return value;
}

const uint8_t* bench_client_rest(BenchClient* client, size_t* size) {
    *size = client->at < client->answer_size ? client->answer_size - client->at : 0;
    return client->answer + client->at;
}
