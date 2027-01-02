#include "protocol_ds1992.h"

#include <stddef.h>

#include "dallas_common.h"

#define DS1992_FAMILY_CODE 0x08U
#define DS1992_FAMILY_NAME "DS1992"

#define DS1992_SRAM_DATA_SIZE          128U
#define DS1992_SRAM_PAGE_SIZE          4U
#define DS1992_COPY_SCRATCH_TIMEOUT_US 100U

#define DS1992_SRAM_DATA_KEY "Sram Data"
#define DS1992_MEMORY_TYPE   "SRAM"

typedef struct {
    DallasCommonRomData rom_data;
    uint8_t sram_data[DS1992_SRAM_DATA_SIZE];
    DallasCommonMemProtocolState state;
} DS1992ProtocolData;

_Static_assert(
    offsetof(DS1992ProtocolData, rom_data) == 0,
    "DS1992ProtocolData.rom_data must be at offset 0");

static bool dallas_ds1992_read(OneWireHost*, iButtonProtocolData*);
static bool dallas_ds1992_write_copy(OneWireHost*, iButtonProtocolData*);
static void dallas_ds1992_emulate(OneWireSlave*, iButtonProtocolData*);
static bool dallas_ds1992_load(FlipperFormat*, uint32_t, iButtonProtocolData*);
static bool dallas_ds1992_save(FlipperFormat*, const iButtonProtocolData*);
static void dallas_ds1992_render_data(FuriString*, const iButtonProtocolData*);
static void dallas_ds1992_render_brief_data(FuriString*, const iButtonProtocolData*);
static void dallas_ds1992_apply_edits(iButtonProtocolData*);

const iButtonProtocolDallasBase ibutton_protocol_ds1992 = {
    .family_code = DS1992_FAMILY_CODE,
    .features = iButtonProtocolFeatureExtData | iButtonProtocolFeatureWriteCopy,
    .write_targets = IBUTTON_WRITE_TARGET_BIT(iButtonWriteTargetTM2004),
    .data_size = sizeof(DS1992ProtocolData),
    .manufacturer = DALLAS_COMMON_MANUFACTURER_NAME,
    .name = DS1992_FAMILY_NAME,

    .read = dallas_ds1992_read,
    .write_copy = dallas_ds1992_write_copy,
    .emulate = dallas_ds1992_emulate,
    .save = dallas_ds1992_save,
    .load = dallas_ds1992_load,
    .render_uid = dallas_common_rom_render_uid,
    .render_data = dallas_ds1992_render_data,
    .render_brief_data = dallas_ds1992_render_brief_data,
    .render_error = dallas_common_rom_render_error,
    .is_valid = dallas_common_rom_is_valid,
    .get_editable_data = dallas_common_rom_get_editable_data,
    .apply_edits = dallas_ds1992_apply_edits,
};

static bool dallas_ds1992_read(OneWireHost* host, iButtonProtocolData* protocol_data) {
    DS1992ProtocolData* data = protocol_data;
    return onewire_host_reset(host) && dallas_common_read_rom(host, &data->rom_data) &&
           dallas_common_read_mem(host, 0, data->sram_data, DS1992_SRAM_DATA_SIZE);
}

static bool dallas_ds1992_write_copy(OneWireHost* host, iButtonProtocolData* protocol_data) {
    DS1992ProtocolData* data = protocol_data;
    return dallas_common_write_mem(
        host,
        DS1992_COPY_SCRATCH_TIMEOUT_US,
        DS1992_SRAM_PAGE_SIZE,
        data->sram_data,
        DS1992_SRAM_DATA_SIZE);
}

static bool dallas_ds1992_reset_callback(bool is_short, void* context) {
    furi_assert(context);
    DS1992ProtocolData* data = context;
    return dallas_common_mem_reset_callback(&data->state, is_short, false);
}

static bool dallas_ds1992_command_callback(uint8_t command, void* context) {
    furi_assert(context);
    DS1992ProtocolData* data = context;
    return dallas_common_mem_command_callback(
        &data->state,
        &data->rom_data,
        data->sram_data,
        DS1992_SRAM_DATA_SIZE,
        command,
        false,
        false,
        dallas_common_emulate_read_mem);
}

static void dallas_ds1992_emulate(OneWireSlave* bus, iButtonProtocolData* protocol_data) {
    DS1992ProtocolData* data = protocol_data;
    dallas_common_mem_emulate(
        bus, &data->state, dallas_ds1992_reset_callback, dallas_ds1992_command_callback, data);
}

static bool dallas_ds1992_load(
    FlipperFormat* ff,
    uint32_t format_version,
    iButtonProtocolData* protocol_data) {
    DS1992ProtocolData* data = protocol_data;
    return dallas_common_load_mem_data(
        ff,
        format_version,
        &data->rom_data,
        DS1992_SRAM_DATA_KEY,
        data->sram_data,
        DS1992_SRAM_DATA_SIZE);
}

static bool dallas_ds1992_save(FlipperFormat* ff, const iButtonProtocolData* protocol_data) {
    const DS1992ProtocolData* data = protocol_data;
    return dallas_common_save_mem_data(
        ff, &data->rom_data, DS1992_SRAM_DATA_KEY, data->sram_data, DS1992_SRAM_DATA_SIZE);
}

static void
    dallas_ds1992_render_data(FuriString* result, const iButtonProtocolData* protocol_data) {
    const DS1992ProtocolData* data = protocol_data;
    dallas_common_render_mem_data(result, data->sram_data, DS1992_SRAM_DATA_SIZE);
}

static void
    dallas_ds1992_render_brief_data(FuriString* result, const iButtonProtocolData* protocol_data) {
    const DS1992ProtocolData* data = protocol_data;
    dallas_common_render_brief_data(
        result, &data->rom_data, data->sram_data, DS1992_SRAM_DATA_SIZE, DS1992_MEMORY_TYPE);
}

static void dallas_ds1992_apply_edits(iButtonProtocolData* protocol_data) {
    DS1992ProtocolData* data = protocol_data;
    dallas_common_apply_edits(&data->rom_data, DS1992_FAMILY_CODE);
}
