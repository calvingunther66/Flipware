/* The registry of the Sub-GHz library in its module slot: the protocols of lib/subghz, then
 * those of all plugin bundles in the order of subghz_plugins_table.c. They run from flash
 * there, so none of the bundles has to be loaded into RAM. It takes the place of
 * lib/subghz/protocols/protocol_items.c, which is what apps with their own copy of the
 * library still get. See documentation/ModuleSlots.md. */

#include <lib/subghz/protocols/protocol_items.h>

#include "remotes1/princeton.h"
#include "remotes1/holtek.h"
#include "remotes1/nice_flo.h"
#include "remotes1/came.h"
#include "remotes1/gate_tx.h"
#include "remotes1/smc5326.h"
#include "remotes1/intertechno_v3.h"
#include "remotes1/dooya.h"
#include "remotes2/came_twee.h"
#include "remotes2/nero_sketch.h"
#include "remotes2/nero_radio.h"
#include "remotes2/ido.h"
#include "remotes2/hormann.h"
#include "remotes2/bett.h"
#include "remotes2/doitrand.h"
#include "remotes2/power_smart.h"
#include "remotes2/clemsa.h"
#include "remotes3/honeywell.h"
#include "remotes3/honeywell_wdb.h"
#include "remotes3/linear.h"
#include "remotes3/linear_delta3.h"
#include "remotes3/megacode.h"
#include "remotes3/chamberlain_code.h"
#include "remotes3/allstar_firefly.h"
#include "ht12x/holtek_ht12x.h"
#include "remotes4/mastercode.h"
#include "remotes4/legrand.h"
#include "remotes4/dickert_mahs.h"
#include "remotes4/gangqi.h"
#include "remotes4/marantec24.h"
#include "remotes4/hollarm.h"
#include "remotes4/hay21.h"
#include "remotes4/revers_rb2.h"
#include "remotes5/magellan.h"
#include "remotes5/feron.h"
#include "remotes5/roger.h"
#include "remotes5/elplast.h"
#include "remotes5/treadmill37.h"
#include "remotes5/doorbell32.h"
#include "remotes5/keyfinder.h"
#include "remotes5/keyfinder2.h"
#include "remotes5/nord_ice.h"
#include "ws1/infactory.h"
#include "ws1/thermopro_tx4.h"
#include "ws1/nexus_th.h"
#include "ws1/gt_wt_02.h"
#include "ws1/gt_wt_03.h"
#include "ws1/acurite_606tx.h"
#include "ws1/acurite_609txc.h"
#include "ws1/acurite_986.h"
#include "ws1/bresser_3ch.h"
#include "ws2/lacrosse_tx.h"
#include "ws2/lacrosse_tx141thbv2.h"
#include "ws2/oregon2.h"
#include "ws2/oregon3.h"
#include "ws2/acurite_592txr.h"
#include "ws2/ambient_weather.h"
#include "ws3/solight_te44.h"
#include "ws3/auriol_hg0601a.h"
#include "ws3/oregon_v1.h"
#include "ws3/tx_8300.h"
#include "ws3/wendox_w6726.h"
#include "ws3/auriol_ahfl.h"
#include "ws3/kedsum_th.h"
#include "ws3/emos_e601x.h"
#include "ws3/acurite_5n1.h"
#include "ws3/vauno_en8822c.h"
#include "tpms/schrader_gg4.h"
#include "x10/x10.h"
#include "ansonic/ansonic.h"
#include "pager/pocsag.h"
#include "bisecur/hormann_bisecur.h"

const SubGhzProtocol* const subghz_protocol_registry_items[] = {
    &subghz_protocol_keeloq,
    &subghz_protocol_faac_slh,
    &subghz_protocol_nice_flor_s,
    &subghz_protocol_came_atomo,
    &subghz_protocol_somfy_telis,
    &subghz_protocol_somfy_keytis,
    &subghz_protocol_raw,
    &subghz_protocol_secplus_v2,
    &subghz_protocol_secplus_v1,
    &subghz_protocol_marantec,
    &subghz_protocol_phoenix_v2,
    &subghz_protocol_alutech_at_4n,
    &subghz_protocol_kinggates_stylo_4k,
    &subghz_protocol_bin_raw,
    &subghz_protocol_beninca_arc,
    &subghz_protocol_jarolift,
    &subghz_protocol_ditec_gol4,
    /* remotes1 */
    &subghz_protocol_princeton,
    &subghz_protocol_holtek,
    &subghz_protocol_nice_flo,
    &subghz_protocol_came,
    &subghz_protocol_gate_tx,
    &subghz_protocol_smc5326,
    &subghz_protocol_intertechno_v3,
    &subghz_protocol_dooya,
    /* remotes2 */
    &subghz_protocol_came_twee,
    &subghz_protocol_nero_sketch,
    &subghz_protocol_nero_radio,
    &subghz_protocol_ido,
    &subghz_protocol_hormann,
    &subghz_protocol_bett,
    &subghz_protocol_doitrand,
    &subghz_protocol_power_smart,
    &subghz_protocol_clemsa,
    /* remotes3 */
    &subghz_protocol_honeywell,
    &subghz_protocol_honeywell_wdb,
    &subghz_protocol_linear,
    &subghz_protocol_linear_delta3,
    &subghz_protocol_megacode,
    &subghz_protocol_chamb_code,
    &subghz_protocol_allstar_firefly,
    /* ht12x */
    &subghz_protocol_holtek_th12x,
    /* remotes4 */
    &subghz_protocol_mastercode,
    &subghz_protocol_legrand,
    &subghz_protocol_dickert_mahs,
    &subghz_protocol_gangqi,
    &subghz_protocol_marantec24,
    &subghz_protocol_hollarm,
    &subghz_protocol_hay21,
    &subghz_protocol_revers_rb2,
    /* remotes5 */
    &subghz_protocol_magellan,
    &subghz_protocol_feron,
    &subghz_protocol_roger,
    &subghz_protocol_elplast,
    &subghz_protocol_treadmill37,
    &subghz_protocol_doorbell32,
    &subghz_protocol_keyfinder,
    &subghz_protocol_keyfinder2,
    &subghz_protocol_nord_ice,
    /* ws1 */
    &ws_protocol_infactory,
    &ws_protocol_thermopro_tx4,
    &ws_protocol_nexus_th,
    &ws_protocol_gt_wt_02,
    &ws_protocol_gt_wt_03,
    &ws_protocol_acurite_606tx,
    &ws_protocol_acurite_609txc,
    &ws_protocol_acurite_986,
    &ws_protocol_bresser_3ch,
    /* ws2 */
    &ws_protocol_lacrosse_tx,
    &ws_protocol_lacrosse_tx141thbv2,
    &ws_protocol_oregon2,
    &ws_protocol_oregon3,
    &ws_protocol_acurite_592txr,
    &ws_protocol_ambient_weather,
    /* ws3 */
    &ws_protocol_solight_te44,
    &ws_protocol_auriol_th,
    &ws_protocol_oregon_v1,
    &ws_protocol_tx_8300,
    &ws_protocol_wendox_w6726,
    &ws_protocol_auriol_ahfl,
    &ws_protocol_kedsum_th,
    &ws_protocol_emose601x,
    &ws_protocol_acurite_5n1,
    &ws_protocol_vauno_en8822c,
    /* tpms */
    &tpms_protocol_schrader_gg4,
    /* x10 */
    &subghz_protocol_x10,
    /* ansonic */
    &subghz_protocol_ansonic,
    /* pager */
    &subghz_protocol_pocsag,
    /* bisecur */
    &subghz_protocol_hormann_bisecur,
};

const SubGhzProtocolRegistry subghz_protocol_registry = {
    .items = subghz_protocol_registry_items,
    .size = COUNT_OF(subghz_protocol_registry_items)};
