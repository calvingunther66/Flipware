#pragma once
#include <rpc/rpc.h>
#include <storage/filesystem_api_defines.h>
#include <pb_decode.h>
#include <flipper.pb.h>

typedef void (*PBMessageHandler)(const PB_Main* msg_request, void* context);

typedef struct {
    bool (*decode_submessage)(pb_istream_t* stream, const pb_field_t* field, void** arg);
    PBMessageHandler message_handler;
    void* context;
} RpcHandler;

void rpc_send(RpcSession* session, PB_Main* main_message);
void rpc_send_and_release(RpcSession* session, PB_Main* main_message);
void rpc_send_and_release_empty(RpcSession* session, uint32_t command_id, PB_CommandStatus status);
void rpc_add_handler(RpcSession* session, pb_size_t message_tag, RpcHandler* handler);

void* rpc_system_storage_alloc(RpcSession* session);
void rpc_system_storage_free(void* ctx);
PB_CommandStatus rpc_system_storage_get_error(FS_Error fs_error);

typedef struct {
    uint32_t read_calls;
    uint32_t write_calls;
    uint32_t read_bytes;
    uint32_t write_bytes;
} RpcStorageStats;

void rpc_system_storage_get_stats(RpcStorageStats* stats);
void rpc_system_storage_reset_stats(void);
