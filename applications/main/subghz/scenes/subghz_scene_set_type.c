#include "../subghz_i.h"
#include "../helpers/subghz_txrx_create_protocol_key.h"
#include "../helpers/subghz_gen_info.h"
#include "subghz_scene_set_type.h"
#include "subghz_scene_start.h"
#include <lib/subghz/blocks/math.h>

#define TAG "SubGhzSetType"

static uint32_t set_type_selected_item = 0;

void subghz_scene_set_type_submenu_callback(void* context, uint32_t index) {
    SubGhz* subghz = context;
    view_dispatcher_send_custom_event(subghz->view_dispatcher, index);
}

static const char* submenu_names[SetTypeMAX] = {
    [SetTypeFaacSLH] = "FAAC SLH",
    [SetTypeGenius] = "Genius",
    [SetTypeBFTMitto] = "BFT Mitto",
    [SetTypeErreka433] = "Erreka",
    [SetTypeSomfyTelis] = "Somfy Telis",
    [SetTypeSomfyKeytis] = "Somfy Keytis",
    [SetTypeANMotorsAT4] = "AN-Motors AT4",
    [SetTypeAlutechAT4N] = "Alutech AT4N",
    [SetTypeRoger_433] = "Roger",
    [SetTypePhoenix_V2_433] = "V2 Phoenix",
    [SetTypeKingGatesStylo4k] = "KingGates Stylo4k",
    [SetTypeBenincaARC] = "Beninca ARC",
    [SetTypeJarolift] = "Jarolift",
    [SetTypeDitecGOL4] = "Ditec GOL4",
    [SetTypeHCS101_433_92] = "KL: HCS101",
    [SetTypeDoorHan] = "KL: DoorHan",
    [SetTypeBeninca] = "KL: Beninca",
    [SetTypeComunello] = "KL: Comunello",
    [SetTypeAllmatic] = "KL: Allmatic",
    [SetTypeMotorline433] = "KL: Motorline",
    [SetTypeCenturion433] = "KL: Centurion",
    [SetTypeMonarch433] = "KL: Monarch",
    [SetTypeJollyMotors433] = "KL: Jolly Motors",
    [SetTypeSommer_FM] = "KL: Sommer FM476",
    [SetTypeSommer_FM12K] = "KL: Sommer FM12K",
    [SetTypeStilmatic] = "KL: Stilmatic",
    [SetTypeIronLogic] = "KL: IronLogic",
    [SetTypeIronLogicSmart] = "KL: IronLogic SM",
    [SetTypeDeaMio433] = "KL: DEA Mio",
    [SetTypeDTMNeo433] = "KL: DTM Neo",
    [SetTypeGibidi433] = "KL: Gibidi",
    [SetTypeGSN] = "KL: GSN",
    [SetTypeAprimatic] = "KL: Aprimatic",
    [SetTypeElmesElectronic] = "KL: Elmes (PL)",
    [SetTypeNormstahl_433_92] = "KL: Normstahl",
    [SetTypeJCM_433_92] = "KL: JCM Tech",
    [SetTypeNovoferm_433_92] = "KL: Novoferm",
    [SetTypeHormannEcoStar_433_92] = "KL: Hormann EcoStar",
    [SetTypeCardinS449_433FM] = "KL: Cardin S449",
    [SetTypePujol433] = "KL: Pujol",
    [SetTypePujol_Vario433] = "KL: Pujol Vario",
    [SetTypeET_Blue433] = "KL: ET Blue",
    [SetTypeET_Blue_Mix433] = "KL: ET Blue Mix",
    [SetTypeATA_PTX4_433] = "KL: ATA PTX4",
    [SetTypeSeav433] = "KL: Seav",
    [SetTypeWisniowski433] = "KL: Wisniowski",
    [SetTypeFadini433] = "KL: Fadini",
    [SetTypeMc_Garcia433] = "KL: Mc Garcia",
    [SetTypeClemsa_Mutancode433] = "KL: Clemsa Mutancode",
    [SetTypeDoormatic433] = "KL: Doormatic",
    [SetTypeElvox433] = "KL: Elvox",
    [SetTypeVerex433] = "KL: Verex",
    [SetTypeFAACRCXT] = "KL: FAAC RC,XT",
    [SetTypeGeniusBravo433] = "KL: Genius TX4RC",
    [SetTypeNiceMHouse_433_92] = "KL: Mhouse",
    [SetTypeNiceSmilo_433_92] = "KL: Nice Smilo",
    [SetTypeNiceFlorS_433_92] = "Nice FloR-S",
    [SetTypeNiceOne_433_92] = "Nice One",
    [SetTypeNiceFlo12bit] = "Nice Flo 12bit",
    [SetTypeNiceFlo24bit] = "Nice Flo 24bit",
    [SetTypeCAME12bit] = "CAME 12bit",
    [SetTypeCAME24bit] = "CAME 24bit",
    [SetTypeCAMETwee] = "CAME TWEE",
    [SetTypeCameAtomo] = "CAME Atomo",
    [SetTypeCAMESpace] = "KL: CAME Space",
    [SetTypePrinceton] = "Princeton",
    [SetTypeZKTeco430] = "ZKTeco 430MHz",
    [SetTypeGangQi_433] = "GangQi",
    [SetTypeHollarm_433] = "Hollarm",
    [SetTypeReversRB2_433] = "Revers RB2",
    [SetTypeMarantec24_868] = "Marantec24",
    [SetTypeMarantec] = "Marantec",
    [SetTypeBETT_433] = "BETT",
    [SetTypeLinear_300_00] = "Linear",
    // [SetTypeNeroSketch] = "Nero Sketch", // Deleted in OFW
    // [SetTypeNeroRadio] = "Nero Radio", // Deleted in OFW
    [SetTypeGateTX] = "Gate TX",
    [SetTypeSecPlus_v1] = "Security+1.0",
    [SetTypeSecPlus_v2] = "Security+2.0",
};

void subghz_scene_set_type_on_enter(void* context) {
    SubGhz* subghz = context;

    for(SetType i = 0; i < SetTypeMAX; i++) {
        submenu_add_item(
            subghz->submenu, submenu_names[i], i, subghz_scene_set_type_submenu_callback, subghz);
    }

    submenu_set_selected_item(subghz->submenu, set_type_selected_item);
    view_dispatcher_switch_to_view(subghz->view_dispatcher, SubGhzViewIdMenu);
}

bool subghz_scene_set_type_generate_protocol_from_infos(SubGhz* subghz) {
    GenInfo gen_info = *subghz->gen_info;
    bool generated_protocol = false;
    switch(gen_info.type) {
    case GenData:
        if(gen_info.data.te) {
            generated_protocol = subghz_txrx_gen_data_protocol_and_te(
                subghz->txrx,
                gen_info.mod,
                gen_info.freq,
                gen_info.data.name,
                gen_info.data.key,
                gen_info.data.bits,
                gen_info.data.te);
        } else {
            generated_protocol = subghz_txrx_gen_data_protocol(
                subghz->txrx,
                gen_info.mod,
                gen_info.freq,
                gen_info.data.name,
                gen_info.data.key,
                gen_info.data.bits);
        }
        break;
    case GenFaacSLH:
        generated_protocol = subghz_txrx_gen_faac_slh_protocol(
            subghz->txrx,
            gen_info.mod,
            gen_info.freq,
            gen_info.faac_slh.serial,
            gen_info.faac_slh.btn,
            gen_info.faac_slh.cnt,
            gen_info.faac_slh.seed,
            gen_info.faac_slh.manuf);
        break;
    case GenKeeloq:
        generated_protocol = subghz_txrx_gen_keeloq_protocol(
            subghz->txrx,
            gen_info.mod,
            gen_info.freq,
            gen_info.keeloq.serial,
            gen_info.keeloq.btn,
            gen_info.keeloq.cnt,
            gen_info.keeloq.manuf);
        break;
    case GenCameAtomo:
        generated_protocol = subghz_txrx_gen_came_atomo_protocol(
            subghz->txrx,
            gen_info.mod,
            gen_info.freq,
            gen_info.came_atomo.serial,
            gen_info.came_atomo.cnt);
        break;
    case GenKeeloqSeed:
        generated_protocol = subghz_txrx_gen_keeloq_seed_protocol(
            subghz->txrx,
            gen_info.mod,
            gen_info.freq,
            gen_info.keeloq_seed.serial,
            gen_info.keeloq_seed.btn,
            gen_info.keeloq_seed.cnt,
            gen_info.keeloq_seed.seed,
            gen_info.keeloq_seed.manuf);
        break;
    case GenAlutechAt4n:
        generated_protocol = subghz_txrx_gen_alutech_at_4n_protocol(
            subghz->txrx,
            gen_info.mod,
            gen_info.freq,
            gen_info.alutech_at_4n.serial,
            gen_info.alutech_at_4n.btn,
            gen_info.alutech_at_4n.cnt);
        break;
    case GenSomfyTelis:
        generated_protocol = subghz_txrx_gen_somfy_telis_protocol(
            subghz->txrx,
            gen_info.mod,
            gen_info.freq,
            gen_info.somfy_telis.serial,
            gen_info.somfy_telis.btn,
            gen_info.somfy_telis.cnt);
        break;
    case GenSomfyKeytis:
        generated_protocol = subghz_txrx_gen_somfy_keytis_protocol(
            subghz->txrx,
            gen_info.mod,
            gen_info.freq,
            gen_info.somfy_keytis.serial,
            gen_info.somfy_keytis.btn,
            gen_info.somfy_keytis.cnt);
        break;
    case GenKingGatesStylo4k:
        generated_protocol = subghz_txrx_gen_kinggates_stylo_4k_protocol(
            subghz->txrx,
            gen_info.mod,
            gen_info.freq,
            gen_info.kinggates_stylo_4k.serial,
            gen_info.kinggates_stylo_4k.btn,
            gen_info.kinggates_stylo_4k.cnt);
        break;
    case GenBenincaARC:
        generated_protocol = subghz_txrx_gen_beninca_arc_protocol(
            subghz->txrx,
            gen_info.mod,
            gen_info.freq,
            gen_info.beninca_arc.serial,
            gen_info.beninca_arc.btn,
            gen_info.beninca_arc.cnt);
        break;
    case GenJarolift:
        generated_protocol = subghz_txrx_gen_jarolift_protocol(
            subghz->txrx,
            gen_info.mod,
            gen_info.freq,
            gen_info.jarolift.serial,
            gen_info.jarolift.btn,
            gen_info.jarolift.cnt);
        break;
    case GenDitecGOL4:
        generated_protocol = subghz_txrx_gen_ditec_gol4_protocol(
            subghz->txrx,
            gen_info.mod,
            gen_info.freq,
            gen_info.ditec_gol4.serial,
            gen_info.ditec_gol4.btn,
            gen_info.ditec_gol4.cnt);
        break;
    case GenNiceFlorS:
        generated_protocol = subghz_txrx_gen_nice_flor_s_protocol(
            subghz->txrx,
            gen_info.mod,
            gen_info.freq,
            gen_info.nice_flor_s.serial,
            gen_info.nice_flor_s.btn,
            gen_info.nice_flor_s.cnt,
            gen_info.nice_flor_s.nice_one);
        break;
    case GenSecPlus1:
        generated_protocol =
            subghz_txrx_gen_secplus_v1_protocol(subghz->txrx, gen_info.mod, gen_info.freq);
        break;
    case GenSecPlus2:
        generated_protocol = subghz_txrx_gen_secplus_v2_protocol(
            subghz->txrx,
            gen_info.mod,
            gen_info.freq,
            gen_info.sec_plus_2.serial,
            gen_info.sec_plus_2.btn,
            gen_info.sec_plus_2.cnt);
        break;
    case GenPhoenixV2:
        generated_protocol = subghz_txrx_gen_phoenix_v2_protocol(
            subghz->txrx,
            gen_info.mod,
            gen_info.freq,
            gen_info.phoenix_v2.serial,
            gen_info.phoenix_v2.cnt);
        break;
    default:
        furi_crash("Not implemented");
        break;
    }

    if(generated_protocol) {
        subghz_file_name_clear(subghz);
        scene_manager_next_scene(subghz->scene_manager, SubGhzSceneSaveName);
    } else {
        furi_string_set(subghz->error_str, "Function requires\nan SD card with\nfresh databases.");
        scene_manager_next_scene(subghz->scene_manager, SubGhzSceneShowError);
    }
    return generated_protocol;
}

bool subghz_scene_set_type_on_event(void* context, SceneManagerEvent event) {
    SubGhz* subghz = context;

    if(event.type == SceneManagerEventTypeCustom) {
        if(event.event >= SetTypeMAX) {
            return false;
        }

        set_type_selected_item = event.event;
        subghz_gen_info_reset(subghz->gen_info);
        subghz_scene_set_type_fill_generation_infos(subghz->gen_info, event.event);

        scene_manager_next_scene(subghz->scene_manager, SubGhzSceneSetFreq);
        return true;
    }

    return false;
}

void subghz_scene_set_type_on_exit(void* context) {
    SubGhz* subghz = context;
    submenu_reset(subghz->submenu);
}
