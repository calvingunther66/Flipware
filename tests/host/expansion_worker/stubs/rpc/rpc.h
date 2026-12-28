#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define RECORD_RPC "rpc"
typedef struct Rpc Rpc;
typedef struct RpcSession RpcSession;
typedef enum {
    RpcOwnerUart,
} RpcOwner;
typedef void (*RpcSendBytesCallback)(void* context, uint8_t* bytes, size_t bytes_len);

RpcSession* rpc_session_open(Rpc* rpc, RpcOwner owner);
void rpc_session_close(RpcSession* session);
void rpc_session_set_context(RpcSession* session, void* context);
void rpc_session_set_send_bytes_callback(RpcSession* session, RpcSendBytesCallback callback);
size_t rpc_session_feed(RpcSession* session, const uint8_t* bytes, size_t size, uint32_t timeout);
