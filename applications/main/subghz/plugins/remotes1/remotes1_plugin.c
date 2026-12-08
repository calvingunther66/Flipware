#include "../subghz_protocol_plugin.h"

#include "gate_tx.h"
#include "nice_flo.h"
#include "came.h"
#include "came_twee.h"
#include "nero_sketch.h"
#include "ido.h"
#include "hormann.h"
#include "nero_radio.h"

SUBGHZ_PROTOCOL_PLUGIN_DEFINE(
    subghz_remotes1_plugin_ep,
    &subghz_protocol_gate_tx,
    &subghz_protocol_nice_flo,
    &subghz_protocol_came,
    &subghz_protocol_came_twee,
    &subghz_protocol_nero_sketch,
    &subghz_protocol_ido,
    &subghz_protocol_hormann,
    &subghz_protocol_nero_radio)
