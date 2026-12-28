#pragma once
#include <cli/cli_command.h>
#include <toolbox/pipe.h>

// `vgm la`: a short capture of all pins with the module's logic analyzer, and
// what each of them did. The VGM Bench app does the rest.
void coproc_cli_la(PipeSide* pipe, FuriString* args);
