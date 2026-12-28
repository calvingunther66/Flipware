#include "../subghz_protocol_plugin.h"

#include "honeywell.h"
#include "honeywell_wdb.h"
#include "linear.h"
#include "linear_delta3.h"
#include "megacode.h"
#include "chamberlain_code.h"
#include "allstar_firefly.h"

SUBGHZ_PROTOCOL_PLUGIN_DEFINE(
    subghz_remotes3_plugin_ep,
    &subghz_protocol_honeywell,
    &subghz_protocol_honeywell_wdb,
    &subghz_protocol_linear,
    &subghz_protocol_linear_delta3,
    &subghz_protocol_megacode,
    &subghz_protocol_chamb_code,
    &subghz_protocol_allstar_firefly)
