#pragma once

#include <lib/subghz/protocols/base.h>

// Compatibility header kept because external apps (e.g. Momentum-Apps tanks)
// include <lib/subghz/protocols/princeton.h>. The decoder/encoder itself
// lives in the subghz_plugin_remotes2 SD plugin.
#define SUBGHZ_PROTOCOL_PRINCETON_NAME "Princeton"
