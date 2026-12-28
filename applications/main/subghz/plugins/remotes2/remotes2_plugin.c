#include "../subghz_protocol_plugin.h"

#include "came_twee.h"
#include "nero_sketch.h"
#include "nero_radio.h"
#include "ido.h"
#include "hormann.h"
#include "bett.h"
#include "doitrand.h"
#include "power_smart.h"
#include "clemsa.h"

SUBGHZ_PROTOCOL_PLUGIN_DEFINE(
    subghz_remotes2_plugin_ep,
    &subghz_protocol_came_twee,
    &subghz_protocol_nero_sketch,
    &subghz_protocol_nero_radio,
    &subghz_protocol_ido,
    &subghz_protocol_hormann,
    &subghz_protocol_bett,
    &subghz_protocol_doitrand,
    &subghz_protocol_power_smart,
    &subghz_protocol_clemsa)
