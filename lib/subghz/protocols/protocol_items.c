#include "protocol_items.h" // IWYU pragma: keep

// Protocols kept in firmware flash: those with exported symbols in api_symbols.csv
// (Add Manually / external apps link against them) and RAW / BinRAW.
// All other protocols live in SD card plugins: applications/main/subghz/plugins/.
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
};

const SubGhzProtocolRegistry subghz_protocol_registry = {
    .items = subghz_protocol_registry_items,
    .size = COUNT_OF(subghz_protocol_registry_items)};
