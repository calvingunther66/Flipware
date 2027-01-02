#include "dallas_common.h"

#include <stddef.h>

#include <core/common_defines.h>
#include <one_wire/maxim_crc.h>
#include <toolbox/pretty_format.h>

#define BITS_IN_BYTE 8U

#define DALLAS_COMMON_ROM_DATA_KEY_V1 "Data"
#define DALLAS_COMMON_ROM_DATA_KEY_V2 "Rom Data"

#define DALLAS_COMMON_COPY_SCRATCH_MIN_TIMEOUT_US 5U
#define DALLAS_COMMON_COPY_SCRATCH_POLL_COUNT     20U

#define DALLAS_COMMON_END_ADDRESS_MASK 0x01F
#define DALLAS_COMMON_STATUS_FLAG_PF   (1U << 5)
#define DALLAS_COMMON_STATUS_FLAG_OF   (1U << 6)
#define DALLAS_COMMON_STATUS_FLAG_AA   (1U << 7)

#define DALLAS_COMMON_BRIEF_HEAD_COUNT 4U
#define DALLAS_COMMON_BRIEF_TAIL_COUNT 3U

#define DALLAS_COMMON_DATA_BYTE_COUNT 4U

#define BITS_IN_KBIT 1024U
#define BITS_IN_MBIT (BITS_IN_KBIT * 1024U)

_Static_assert(
    offsetof(DallasCommonRomProtocolData, rom_data) == 0,
    "DallasCommonRomProtocolData.rom_data must be at offset 0");

bool dallas_common_skip_rom(OneWireHost* host) {
    onewire_host_write(host, DALLAS_COMMON_CMD_SKIP_ROM);
    return true;
}

bool dallas_common_read_rom(OneWireHost* host, DallasCommonRomData* rom_data) {
    onewire_host_write(host, DALLAS_COMMON_CMD_READ_ROM);
    onewire_host_read_bytes(host, rom_data->bytes, sizeof(DallasCommonRomData));

    return dallas_common_is_valid_crc(rom_data);
}

bool dallas_common_write_scratchpad(
    OneWireHost* host,
    uint16_t address,
    const uint8_t* data,
    size_t data_size) {
    onewire_host_write(host, DALLAS_COMMON_CMD_WRITE_SCRATCH);
    onewire_host_write(host, (uint8_t)address);
    onewire_host_write(host, (uint8_t)(address >> BITS_IN_BYTE));

    onewire_host_write_bytes(host, data, data_size);

    return true;
}

bool dallas_common_read_scratchpad(
    OneWireHost* host,
    DallasCommonAddressRegs* regs,
    uint8_t* data,
    size_t data_size) {
    onewire_host_write(host, DALLAS_COMMON_CMD_READ_SCRATCH);
    onewire_host_read_bytes(host, regs->bytes, sizeof(DallasCommonAddressRegs));
    onewire_host_read_bytes(host, data, data_size);

    return true;
}

bool dallas_common_copy_scratchpad(
    OneWireHost* host,
    const DallasCommonAddressRegs* regs,
    uint32_t timeout_us) {
    onewire_host_write(host, DALLAS_COMMON_CMD_COPY_SCRATCH);
    onewire_host_write_bytes(host, regs->bytes, sizeof(DallasCommonAddressRegs));

    const uint32_t poll_delay =
        MAX(timeout_us / DALLAS_COMMON_COPY_SCRATCH_POLL_COUNT,
            DALLAS_COMMON_COPY_SCRATCH_MIN_TIMEOUT_US);

    uint32_t time_elapsed;
    for(time_elapsed = 0; time_elapsed < timeout_us; time_elapsed += poll_delay) {
        if(!onewire_host_read_bit(host)) break;
        furi_delay_us(poll_delay);
    }

    return time_elapsed < timeout_us;
}

bool dallas_common_read_mem(OneWireHost* host, uint16_t address, uint8_t* data, size_t data_size) {
    onewire_host_write(host, DALLAS_COMMON_CMD_READ_MEM);

    onewire_host_write(host, (uint8_t)address);
    onewire_host_write(host, (uint8_t)(address >> BITS_IN_BYTE));

    onewire_host_read_bytes(host, data, (uint16_t)data_size);

    return true;
}

bool dallas_common_write_mem(
    OneWireHost* host,
    uint32_t timeout_us,
    size_t page_size,
    const uint8_t* data,
    size_t data_size) {
    // Data size must be a multiple of page size
    furi_check(data_size % page_size == 0);

    DallasCommonAddressRegs regs;
    uint8_t* scratch = malloc(page_size);

    size_t i;
    for(i = 0; i < data_size; i += page_size) {
        const uint8_t* data_ptr = data + i;

        // Write scratchpad with the next page value
        if(!onewire_host_reset(host)) break;
        if(!dallas_common_skip_rom(host)) break;
        if(!dallas_common_write_scratchpad(host, i, data_ptr, page_size)) break;

        // Read back the scratchpad contents and address registers
        if(!onewire_host_reset(host)) break;
        if(!dallas_common_skip_rom(host)) break;
        if(!dallas_common_read_scratchpad(host, &regs, scratch, page_size)) break;

        // Verify scratchpad contents
        if(memcmp(data_ptr, scratch, page_size) != 0) break;

        // Write scratchpad to internal memory
        if(!onewire_host_reset(host)) break;
        if(!dallas_common_skip_rom(host)) break;
        if(!dallas_common_copy_scratchpad(host, &regs, timeout_us)) break;

        // Read back the address registers again
        if(!onewire_host_reset(host)) break;
        if(!dallas_common_skip_rom(host)) break;
        if(!dallas_common_read_scratchpad(host, &regs, scratch, 0)) break;

        // Check if AA flag is set
        if(!(regs.fields.status & DALLAS_COMMON_STATUS_FLAG_AA)) break;
    }

    free(scratch);

    return i == data_size;
}

bool dallas_common_emulate_search_rom(OneWireSlave* bus, const DallasCommonRomData* rom_data) {
    for(size_t i = 0; i < sizeof(DallasCommonRomData); i++) {
        for(size_t j = 0; j < BITS_IN_BYTE; j++) {
            bool bit = (rom_data->bytes[i] >> j) & 0x01;

            if(!onewire_slave_send_bit(bus, bit)) return false;
            if(!onewire_slave_send_bit(bus, !bit)) return false;

            onewire_slave_receive_bit(bus);
            // TODO FL-3530: check for errors and return if any
        }
    }

    return true;
}

bool dallas_common_emulate_read_rom(OneWireSlave* bus, const DallasCommonRomData* rom_data) {
    return onewire_slave_send(bus, rom_data->bytes, sizeof(DallasCommonRomData));
}

bool dallas_common_emulate_read_mem(OneWireSlave* bus, const uint8_t* data, size_t data_size) {
    bool success = false;

    union {
        uint8_t bytes[sizeof(uint16_t)];
        uint16_t word;
    } address;

    do {
        if(!onewire_slave_receive(bus, address.bytes, sizeof(address))) break;
        if(address.word >= data_size) break;
        if(!onewire_slave_send(bus, data + address.word, data_size - address.word)) break;

        success = true;
    } while(false);

    return success;
}

bool dallas_common_save_rom_data(FlipperFormat* ff, const DallasCommonRomData* rom_data) {
    return flipper_format_write_hex(
        ff, DALLAS_COMMON_ROM_DATA_KEY_V2, rom_data->bytes, sizeof(DallasCommonRomData));
}

bool dallas_common_load_rom_data(
    FlipperFormat* ff,
    uint32_t format_version,
    DallasCommonRomData* rom_data) {
    switch(format_version) {
    case 1:
        return flipper_format_read_hex(
            ff, DALLAS_COMMON_ROM_DATA_KEY_V1, rom_data->bytes, sizeof(DallasCommonRomData));
    case 2:
        return flipper_format_read_hex(
            ff, DALLAS_COMMON_ROM_DATA_KEY_V2, rom_data->bytes, sizeof(DallasCommonRomData));
    default:
        return false;
    }
}

bool dallas_common_save_mem_data(
    FlipperFormat* ff,
    const DallasCommonRomData* rom_data,
    const char* mem_key,
    const uint8_t* mem_data,
    size_t mem_size) {
    bool success = false;

    do {
        if(!dallas_common_save_rom_data(ff, rom_data)) break;
        if(!flipper_format_write_hex(ff, mem_key, mem_data, mem_size)) break;
        success = true;
    } while(false);

    return success;
}

bool dallas_common_load_mem_data(
    FlipperFormat* ff,
    uint32_t format_version,
    DallasCommonRomData* rom_data,
    const char* mem_key,
    uint8_t* mem_data,
    size_t mem_size) {
    bool success = false;

    do {
        if(format_version < 2) break;
        if(!dallas_common_load_rom_data(ff, format_version, rom_data)) break;
        if(!flipper_format_read_hex(ff, mem_key, mem_data, mem_size)) break;
        success = true;
    } while(false);

    return success;
}

bool dallas_common_is_valid_crc(const DallasCommonRomData* rom_data) {
    const uint8_t crc_calculated =
        maxim_crc8(rom_data->bytes, sizeof(DallasCommonRomData) - 1, MAXIM_CRC8_INIT);
    const uint8_t crc_received = rom_data->fields.checksum;

    return crc_calculated == crc_received;
}

void dallas_common_render_uid(FuriString* result, const DallasCommonRomData* rom_data) {
    furi_string_cat_printf(result, "ID: ");
    for(size_t i = 0; i < sizeof(DallasCommonRomData); ++i) {
        furi_string_cat_printf(result, "%02X ", rom_data->bytes[i]);
    }
}

void dallas_common_render_mem_data(FuriString* result, const uint8_t* mem_data, size_t mem_size) {
    furi_string_cat_printf(result, "\e#Memory Data\n--------------------\n");

    pretty_format_bytes_hex_canonical(
        result, DALLAS_COMMON_DATA_BYTE_COUNT, PRETTY_FORMAT_FONT_MONOSPACE, mem_data, mem_size);
}

void dallas_common_render_brief_data(
    FuriString* result,
    const DallasCommonRomData* rom_data,
    const uint8_t* mem_data,
    size_t mem_size,
    const char* mem_name) {
    UNUSED(mem_data);

    dallas_common_render_uid(result, rom_data);
    furi_string_cat_printf(result, "\nFamily Code: %02X\n", rom_data->bytes[0]);

    const char* size_prefix = "";
    size_t mem_size_bits = mem_size * BITS_IN_BYTE;

    if(mem_size_bits >= BITS_IN_MBIT) {
        size_prefix = "M";
        mem_size_bits /= BITS_IN_MBIT;
    } else if(mem_size_bits >= BITS_IN_KBIT) {
        size_prefix = "K";
        mem_size_bits /= BITS_IN_KBIT;
    }

    furi_string_cat_printf(result, "%s: %zu %sbit\n", mem_name, mem_size_bits, size_prefix);
}

void dallas_common_render_crc_error(FuriString* result, const DallasCommonRomData* rom_data) {
    furi_string_set(result, "\e#CRC Error\e#\n");

    const size_t data_size = sizeof(DallasCommonRomData);

    for(size_t i = 0; i < data_size; ++i) {
        furi_string_cat_printf(
            result, (i < data_size - 1) ? "%02X " : "\e!%02X\e!", rom_data->bytes[i]);
    }

    furi_string_cat_printf(
        result,
        "\nExpected CRC: \e!%02X\e!",
        maxim_crc8(rom_data->bytes, sizeof(DallasCommonRomData) - 1, MAXIM_CRC8_INIT));
}

void dallas_common_apply_edits(DallasCommonRomData* rom_data, uint8_t family_code) {
    rom_data->fields.family_code = family_code;
    const uint8_t crc =
        maxim_crc8(rom_data->bytes, sizeof(DallasCommonRomData) - 1, MAXIM_CRC8_INIT);
    rom_data->fields.checksum = crc;
}

bool dallas_common_rom_read(OneWireHost* host, iButtonProtocolData* protocol_data) {
    DallasCommonRomData* rom_data = protocol_data;
    return onewire_host_reset(host) && dallas_common_read_rom(host, rom_data);
}

static bool dallas_common_rom_reset_callback(bool is_short, void* context) {
    furi_assert(context);
    DallasCommonRomProtocolData* data = context;
    if(!is_short) {
        onewire_slave_set_overdrive(data->bus, is_short);
    }
    return !is_short;
}

static bool dallas_common_rom_command_callback(
    uint8_t command,
    DallasCommonRomProtocolData* data,
    bool support_legacy_read_rom) {
    furi_assert(data);
    OneWireSlave* bus = data->bus;

    switch(command) {
    case DALLAS_COMMON_CMD_SEARCH_ROM:
        dallas_common_emulate_search_rom(bus, &data->rom_data);
        break;
    case DALLAS_COMMON_CMD_READ_ROM:
        dallas_common_emulate_read_rom(bus, &data->rom_data);
        break;
    case DALLAS_COMMON_CMD_LEGACY_READ_ROM:
        if(support_legacy_read_rom) {
            dallas_common_emulate_read_rom(bus, &data->rom_data);
        }
        break;
    default:
        break;
    }

    // No support for multiple consecutive commands
    return false;
}

static bool dallas_common_rom_command_callback_standard(uint8_t command, void* context) {
    return dallas_common_rom_command_callback(command, context, false);
}

static bool dallas_common_rom_command_callback_legacy(uint8_t command, void* context) {
    return dallas_common_rom_command_callback(command, context, true);
}

void dallas_common_rom_emulate(
    OneWireSlave* bus,
    iButtonProtocolData* protocol_data,
    bool support_legacy_read_rom) {
    DallasCommonRomProtocolData* data = protocol_data;
    data->bus = bus;

    onewire_slave_set_reset_callback(bus, dallas_common_rom_reset_callback, protocol_data);
    onewire_slave_set_command_callback(
        bus,
        support_legacy_read_rom ? dallas_common_rom_command_callback_legacy :
                                  dallas_common_rom_command_callback_standard,
        protocol_data);
}

void dallas_common_rom_emulate_standard(OneWireSlave* bus, iButtonProtocolData* protocol_data) {
    dallas_common_rom_emulate(bus, protocol_data, false);
}

void dallas_common_rom_emulate_legacy(OneWireSlave* bus, iButtonProtocolData* protocol_data) {
    dallas_common_rom_emulate(bus, protocol_data, true);
}

bool dallas_common_rom_save(FlipperFormat* ff, const iButtonProtocolData* protocol_data) {
    const DallasCommonRomData* rom_data = protocol_data;
    return dallas_common_save_rom_data(ff, rom_data);
}

bool dallas_common_rom_load(
    FlipperFormat* ff,
    uint32_t format_version,
    iButtonProtocolData* protocol_data) {
    DallasCommonRomData* rom_data = protocol_data;
    return dallas_common_load_rom_data(ff, format_version, rom_data);
}

void dallas_common_rom_render_uid(FuriString* result, const iButtonProtocolData* protocol_data) {
    const DallasCommonRomData* rom_data = protocol_data;
    dallas_common_render_uid(result, rom_data);
}

void dallas_common_rom_render_brief_data(
    FuriString* result,
    const iButtonProtocolData* protocol_data) {
    const DallasCommonRomData* rom_data = protocol_data;

    dallas_common_render_uid(result, rom_data);
    furi_string_cat_printf(result, "\nFamily Code: %02X\n", rom_data->bytes[0]);
}

void dallas_common_rom_render_error(FuriString* result, const iButtonProtocolData* protocol_data) {
    const DallasCommonRomData* rom_data = protocol_data;

    if(!dallas_common_is_valid_crc(rom_data)) {
        dallas_common_render_crc_error(result, rom_data);
    }
}

bool dallas_common_rom_is_valid(const iButtonProtocolData* protocol_data) {
    const DallasCommonRomData* rom_data = protocol_data;
    return dallas_common_is_valid_crc(rom_data);
}

void dallas_common_rom_get_editable_data(
    iButtonEditableData* editable_data,
    iButtonProtocolData* protocol_data) {
    DallasCommonRomData* rom_data = protocol_data;
    editable_data->ptr = rom_data->bytes;
    editable_data->size = sizeof(DallasCommonRomData);
}

bool dallas_common_mem_reset_callback(
    DallasCommonMemProtocolState* state,
    bool is_short,
    bool support_overdrive) {
    furi_assert(state);

    if(support_overdrive || !is_short) {
        state->command_state = DallasCommonCommandStateIdle;
        onewire_slave_set_overdrive(state->bus, is_short);
        return true;
    }

    return false;
}

bool dallas_common_mem_command_callback(
    DallasCommonMemProtocolState* state,
    const DallasCommonRomData* rom_data,
    const uint8_t* mem_data,
    size_t mem_size,
    uint8_t command,
    bool support_overdrive,
    bool continue_after_read_mem,
    DallasCommonEmulateReadMemFunc read_mem_cb) {
    furi_assert(state);
    furi_assert(rom_data);
    furi_assert(mem_data);
    furi_assert(read_mem_cb);

    OneWireSlave* bus = state->bus;

    switch(command) {
    case DALLAS_COMMON_CMD_SEARCH_ROM:
        if(state->command_state == DallasCommonCommandStateIdle) {
            state->command_state = DallasCommonCommandStateRomCmd;
            return dallas_common_emulate_search_rom(bus, rom_data);

        } else if(state->command_state == DallasCommonCommandStateRomCmd) {
            state->command_state = DallasCommonCommandStateMemCmd;
            const bool read_ok = read_mem_cb(bus, mem_data, mem_size);
            return continue_after_read_mem ? read_ok : false;

        } else {
            return false;
        }

    case DALLAS_COMMON_CMD_READ_ROM:
        if(state->command_state == DallasCommonCommandStateIdle) {
            state->command_state = DallasCommonCommandStateRomCmd;
            return dallas_common_emulate_read_rom(bus, rom_data);
        } else {
            return false;
        }

    case DALLAS_COMMON_CMD_SKIP_ROM:
        if(state->command_state == DallasCommonCommandStateIdle) {
            state->command_state = DallasCommonCommandStateRomCmd;
            return true;
        } else {
            return false;
        }

    case DALLAS_COMMON_CMD_OVERDRIVE_SKIP_ROM:
        if(support_overdrive && state->command_state == DallasCommonCommandStateIdle) {
            state->command_state = DallasCommonCommandStateRomCmd;
            onewire_slave_set_overdrive(bus, true);
            return true;
        } else {
            return false;
        }

    case DALLAS_COMMON_CMD_MATCH_ROM:
    case DALLAS_COMMON_CMD_OVERDRIVE_MATCH_ROM:
        /* TODO FL-3533: Match ROM command support */
    default:
        return false;
    }
}

void dallas_common_mem_emulate(
    OneWireSlave* bus,
    DallasCommonMemProtocolState* state,
    OneWireSlaveResetCallback reset_cb,
    OneWireSlaveCommandCallback command_cb,
    iButtonProtocolData* protocol_data) {
    state->bus = bus;

    onewire_slave_set_reset_callback(bus, reset_cb, protocol_data);
    onewire_slave_set_command_callback(bus, command_cb, protocol_data);
}
