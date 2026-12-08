#include "../subghz_protocol_plugin.h"

#include "feron.h"
#include "roger.h"
#include "elplast.h"
#include "treadmill37.h"
#include "doorbell32.h"
#include "keyfinder.h"
#include "keyfinder2.h"
#include "nord_ice.h"
#include "allstar_firefly.h"

SUBGHZ_PROTOCOL_PLUGIN_DEFINE(
    subghz_remotes5_plugin_ep,
    &subghz_protocol_feron,
    &subghz_protocol_roger,
    &subghz_protocol_elplast,
    &subghz_protocol_treadmill37,
    &subghz_protocol_doorbell32,
    &subghz_protocol_keyfinder,
    &subghz_protocol_keyfinder2,
    &subghz_protocol_nord_ice,
    &subghz_protocol_allstar_firefly)
