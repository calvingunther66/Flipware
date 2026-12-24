#include "protocol_ds1990.h"

#include "dallas_common.h"

#define DS1990_FAMILY_CODE 0x01U
#define DS1990_FAMILY_NAME "DS1990"

static void dallas_ds1990_apply_edits(iButtonProtocolData*);

const iButtonProtocolDallasBase ibutton_protocol_ds1990 = {
    .family_code = DS1990_FAMILY_CODE,
    .write_targets = IBUTTON_WRITE_TARGET_BIT(iButtonWriteTargetRW1990_1) |
                     IBUTTON_WRITE_TARGET_BIT(iButtonWriteTargetRW1990_2) |
                     IBUTTON_WRITE_TARGET_BIT(iButtonWriteTargetTM2004) |
                     IBUTTON_WRITE_TARGET_BIT(iButtonWriteTargetTM01x),
    .data_size = sizeof(DallasCommonRomProtocolData),
    .manufacturer = DALLAS_COMMON_MANUFACTURER_NAME,
    .name = DS1990_FAMILY_NAME,

    .read = dallas_common_rom_read,
    .write_copy = NULL, /* No data to write a copy */
    .emulate = dallas_common_rom_emulate_legacy,
    .save = dallas_common_rom_save,
    .load = dallas_common_rom_load,
    .render_uid = dallas_common_rom_render_uid,
    .render_data = NULL, /* No data to render */
    .render_brief_data = dallas_common_rom_render_brief_data,
    .render_error = dallas_common_rom_render_error,
    .is_valid = dallas_common_rom_is_valid,
    .get_editable_data = dallas_common_rom_get_editable_data,
    .apply_edits = dallas_ds1990_apply_edits,
};

static void dallas_ds1990_apply_edits(iButtonProtocolData* protocol_data) {
    DallasCommonRomProtocolData* data = protocol_data;
    dallas_common_apply_edits(&data->rom_data, DS1990_FAMILY_CODE);
}
