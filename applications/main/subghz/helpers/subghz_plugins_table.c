#include "subghz_plugins_table.h"

#include <furi.h>

// Protocol names are the strings of the *_NAME macros in plugins/<bundle>/*.h.
static const char* const remotes1_names[] = {
    "GateTX",
    "Nice FLO",
    "CAME",
    "CAME TWEE",
    "Nero Sketch",
    "iDo 117/111",
    "Hormann HSM",
    "Nero Radio",
};
static const char* const remotes2_names[] = {
    "Princeton",
    "Linear",
    "MegaCode",
    "Holtek",
    "Cham_Code",
    "Power Smart",
    "BETT",
    "Doitrand",
};
static const char* const remotes3_names[] = {
    "Honeywell Sec",
    "Honeywell",
    "Magellan",
    "Intertechno_V3",
    "Clemsa",
    "SMC5326",
    "LinearDelta3",
    "Dooya",
};
static const char* const ht12x_names[] = {"Holtek_HT12X"};
static const char* const remotes4_names[] = {
    "Mastercode",
    "Legrand",
    "Dickert_MAHS",
    "GangQi",
    "Marantec24",
    "Hollarm",
    "Hay21",
    "Revers_RB2",
};
static const char* const remotes5_names[] = {
    "Feron",
    "Roger",
    "Elplast",
    "Treadmill37",
    "Doorbell32",
    "KeyFinder",
    "KeyFinder2",
    "Nord ICE",
    "Allstar Firefly",
};
static const char* const ansonic_names[] = {"Ansonic"};
static const char* const ws1_names[] = {
    "inFactory-TH",
    "ThermoPRO-TX4",
    "Nexus-TH",
    "GT-WT02",
    "GT-WT03",
    "Acurite-606TX",
    "Acurite-609TXC",
    "Acurite-986",
    "Bresser-3CH",
};
static const char* const ws2_names[] = {
    "LaCrosse_TX",
    "TX141THBv2",
    "Oregon2",
    "Oregon3",
    "Acurite 592TXR",
    "Ambient_Weather",
};
static const char* const ws3_names[] = {
    "Solight TE44",
    "Auriol HG06061",
    "Oregon-v1",
    "TX8300",
    "Wendox W6726",
    "Auriol AHFL",
    "Kedsum-TH",
    "EMOS E601x",
    "Acurite 5n1",
    "Vauno-EN8822C",
};
static const char* const tpms_names[] = {"Schrader GG4"};
static const char* const pager_names[] = {"POCSAG"};
static const char* const x10_names[] = {"X10"};
static const char* const bisecur_names[] = {"Hormann BiSecur"};

// Order is the order bundles are added to the registry, and so the order decoders see pulses:
// everyday remote bundles come before weather stations so core remotes load first if heap gets
// tight; Honeywell Sec precedes Honeywell, and weather part 1 precedes part 2 (Bresser 3CH before
// LaCrosse).
const SubGhzPluginBundle subghz_plugin_bundles[] = {
    {"remotes1",
     "subghz_plugin_remotes1.fal",
     SubGhzProtocolFlag_AM,
     remotes1_names,
     COUNT_OF(remotes1_names)},
    {"remotes2",
     "subghz_plugin_remotes2.fal",
     SubGhzProtocolFlag_AM,
     remotes2_names,
     COUNT_OF(remotes2_names)},
    {"remotes3",
     "subghz_plugin_remotes3.fal",
     SubGhzProtocolFlag_AM,
     remotes3_names,
     COUNT_OF(remotes3_names)},
    {"ht12x",
     "subghz_plugin_ht12x.fal",
     SubGhzProtocolFlag_AM | SubGhzProtocolFlag_FM,
     ht12x_names,
     COUNT_OF(ht12x_names)},
    {"remotes4",
     "subghz_plugin_remotes4.fal",
     SubGhzProtocolFlag_AM,
     remotes4_names,
     COUNT_OF(remotes4_names)},
    {"remotes5",
     "subghz_plugin_remotes5.fal",
     SubGhzProtocolFlag_AM,
     remotes5_names,
     COUNT_OF(remotes5_names)},
    {"ws1", "subghz_plugin_ws1.fal", SubGhzProtocolFlag_AM, ws1_names, COUNT_OF(ws1_names)},
    {"ws2", "subghz_plugin_ws2.fal", SubGhzProtocolFlag_AM, ws2_names, COUNT_OF(ws2_names)},
    {"ws3", "subghz_plugin_ws3.fal", SubGhzProtocolFlag_AM, ws3_names, COUNT_OF(ws3_names)},
    {"tpms", "subghz_plugin_tpms.fal", SubGhzProtocolFlag_AM, tpms_names, COUNT_OF(tpms_names)},
    {"x10", "subghz_plugin_x10.fal", SubGhzProtocolFlag_AM, x10_names, COUNT_OF(x10_names)},
    {"ansonic",
     "subghz_plugin_ansonic.fal",
     SubGhzProtocolFlag_FM,
     ansonic_names,
     COUNT_OF(ansonic_names)},
    {"pager", "subghz_plugin_pager.fal", SubGhzProtocolFlag_FM, pager_names, COUNT_OF(pager_names)},
    {"bisecur",
     "subghz_plugin_bisecur.fal",
     SubGhzProtocolFlag_FM,
     bisecur_names,
     COUNT_OF(bisecur_names)},
};

const size_t subghz_plugin_bundle_count = COUNT_OF(subghz_plugin_bundles);
