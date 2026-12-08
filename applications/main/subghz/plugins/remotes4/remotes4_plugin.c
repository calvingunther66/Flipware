#include "../subghz_protocol_plugin.h"

#include "mastercode.h"
#include "legrand.h"
#include "dickert_mahs.h"
#include "gangqi.h"
#include "marantec24.h"
#include "hollarm.h"
#include "hay21.h"
#include "revers_rb2.h"

SUBGHZ_PROTOCOL_PLUGIN_DEFINE(
    subghz_remotes4_plugin_ep,
    &subghz_protocol_mastercode,
    &subghz_protocol_legrand,
    &subghz_protocol_dickert_mahs,
    &subghz_protocol_gangqi,
    &subghz_protocol_marantec24,
    &subghz_protocol_hollarm,
    &subghz_protocol_hay21,
    &subghz_protocol_revers_rb2)
