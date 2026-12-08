#include "../subghz_protocol_plugin.h"

#include "princeton.h"
#include "linear.h"
#include "megacode.h"
#include "holtek.h"
#include "chamberlain_code.h"
#include "power_smart.h"
#include "bett.h"
#include "doitrand.h"

SUBGHZ_PROTOCOL_PLUGIN_DEFINE(
    subghz_remotes2_plugin_ep,
    &subghz_protocol_princeton,
    &subghz_protocol_linear,
    &subghz_protocol_megacode,
    &subghz_protocol_holtek,
    &subghz_protocol_chamb_code,
    &subghz_protocol_power_smart,
    &subghz_protocol_bett,
    &subghz_protocol_doitrand)
