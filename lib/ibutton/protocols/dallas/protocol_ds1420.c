#include "protocol_ds1420.h"

#include "dallas_common.h"

#define DS1420_FAMILY_CODE 0x81U
#define DS1420_FAMILY_NAME "DS1420"

static void dallas_ds1420_apply_edits(iButtonProtocolData*);

const iButtonProtocolDallasBase ibutton_protocol_ds1420 = {
    .family_code = DS1420_FAMILY_CODE,
    .write_targets = IBUTTON_WRITE_TARGET_BIT(iButtonWriteTargetRW1990_1) |
                     IBUTTON_WRITE_TARGET_BIT(iButtonWriteTargetRW1990_2) |
                     IBUTTON_WRITE_TARGET_BIT(iButtonWriteTargetTM2004),
    .data_size = sizeof(DallasCommonRomProtocolData),
    .manufacturer = DALLAS_COMMON_MANUFACTURER_NAME,
    .name = DS1420_FAMILY_NAME,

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
    .apply_edits = dallas_ds1420_apply_edits,
};

static void dallas_ds1420_apply_edits(iButtonProtocolData* protocol_data) {
    DallasCommonRomProtocolData* data = protocol_data;
    dallas_common_apply_edits(&data->rom_data, DS1420_FAMILY_CODE);
}
