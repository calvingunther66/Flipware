#pragma once
/*
 * Runs jobs of the Bench on the module, one at a time:
 *
 *   bench_client_begin(client, BenchLinkGenPwm);
 *   bench_client_put(client, channel, 1);
 *   if(bench_client_send(client) == BenchLinkOk) real = bench_client_get(client, 4);
 */
#include "bench_link.h"

#include <furi.h>

typedef struct BenchClient BenchClient;

BenchClient* bench_client_alloc(void);
void bench_client_free(BenchClient* client);

// NULL when there is a module with the Bench, or else what is wrong.
const char* bench_client_problem(BenchClient* client);
// The same about a failed job
const char* bench_client_error(BenchLinkStatus status);

void bench_client_begin(BenchClient* client, BenchLinkOp op);
void bench_client_put(BenchClient* client, uint32_t value, uint8_t size);
void bench_client_put_bytes(BenchClient* client, const void* data, size_t size);
BenchLinkStatus bench_client_send(BenchClient* client);

// The answer, from the start on. Zeros after its end.
uint64_t bench_client_get(BenchClient* client, uint8_t size);
// What is left of it
const uint8_t* bench_client_rest(BenchClient* client, size_t* size);
