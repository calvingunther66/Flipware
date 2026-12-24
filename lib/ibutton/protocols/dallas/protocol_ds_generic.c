#include "protocol_ds_generic.h"

#include <core/core_defines.h>

#include "dallas_common.h"

#define DALLAS_GENERIC_FAMILY_CODE 0x00U
#define DALLAS_GENERIC_FAMILY_NAME "(non-specific)"

static void ds_generic_render_error(FuriString*, const iButtonProtocolData*);
static bool ds_generic_is_data_valid(const iButtonProtocolData*);
static void ds_generic_apply_edits(iButtonProtocolData*);

const iButtonProtocolDallasBase ibutton_protocol_ds_generic = {
    .family_code = DALLAS_GENERIC_FAMILY_CODE,
    .write_targets = IBUTTON_WRITE_TARGET_BIT(iButtonWriteTargetTM2004),
    .data_size = sizeof(DallasCommonRomProtocolData),
    .manufacturer = DALLAS_COMMON_MANUFACTURER_NAME,
    .name = DALLAS_GENERIC_FAMILY_NAME,

    .read = dallas_common_rom_read,
    .write_copy = NULL, /* No data to write a copy */
    .emulate = dallas_common_rom_emulate_standard,
    .save = dallas_common_rom_save,
    .load = dallas_common_rom_load,
    .render_data = NULL, /* No data to render */
    .render_uid = dallas_common_rom_render_uid,
    .render_brief_data = dallas_common_rom_render_uid,
    .render_error = ds_generic_render_error,
    .is_valid = ds_generic_is_data_valid,
    .get_editable_data = dallas_common_rom_get_editable_data,
    .apply_edits = ds_generic_apply_edits,
};

static void ds_generic_render_error(FuriString* result, const iButtonProtocolData* protocol_data) {
    UNUSED(result);
    UNUSED(protocol_data);
}

static bool ds_generic_is_data_valid(const iButtonProtocolData* protocol_data) {
    UNUSED(protocol_data);
    return true;
}

static void ds_generic_apply_edits(iButtonProtocolData* protocol_data) {
    UNUSED(protocol_data);
}
