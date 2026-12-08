#include "../subghz_protocol_plugin.h"

#include "honeywell.h"
#include "honeywell_wdb.h"
#include "magellan.h"
#include "intertechno_v3.h"
#include "clemsa.h"
#include "smc5326.h"
#include "linear_delta3.h"
#include "dooya.h"

SUBGHZ_PROTOCOL_PLUGIN_DEFINE(
    subghz_remotes3_plugin_ep,
    &subghz_protocol_honeywell,
    &subghz_protocol_honeywell_wdb,
    &subghz_protocol_magellan,
    &subghz_protocol_intertechno_v3,
    &subghz_protocol_clemsa,
    &subghz_protocol_smc5326,
    &subghz_protocol_linear_delta3,
    &subghz_protocol_dooya)
