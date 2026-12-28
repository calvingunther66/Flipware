#include "../subghz_protocol_plugin.h"

#include "princeton.h"
#include "holtek.h"
#include "nice_flo.h"
#include "came.h"
#include "gate_tx.h"
#include "smc5326.h"
#include "intertechno_v3.h"
#include "dooya.h"

SUBGHZ_PROTOCOL_PLUGIN_DEFINE(
    subghz_remotes1_plugin_ep,
    &subghz_protocol_princeton,
    &subghz_protocol_holtek,
    &subghz_protocol_nice_flo,
    &subghz_protocol_came,
    &subghz_protocol_gate_tx,
    &subghz_protocol_smc5326,
    &subghz_protocol_intertechno_v3,
    &subghz_protocol_dooya)
