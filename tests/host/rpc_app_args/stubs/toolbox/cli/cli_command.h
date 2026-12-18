#pragma once
#include <furi.h>
#include <toolbox/pipe.h>

typedef enum {
    CliCommandFlagDefault = 0,
    CliCommandFlagParallelSafe = (1 << 0),
} CliCommandFlag;

#define CLI_COMMAND_INTERFACE(name, fn, flags, stack_size, appid)                  \
    void test_invoke_loader_cli(PipeSide* pipe, FuriString* args, void* context) { \
        fn(pipe, args, context);                                                   \
    }
