#pragma once

#include <stdbool.h>
#include <toolbox/pipe.h>

#define CliCommandFlagDefault 0
#define CLI_APPID             "cli"

#define CLI_COMMAND_INTERFACE(name, execute_fn, flags, stack_size, appid) \
    static void* const _cli_unused_##name = (void*)(execute_fn)

bool cli_is_pipe_broken_or_is_etx_next_char(PipeSide* pipe);
