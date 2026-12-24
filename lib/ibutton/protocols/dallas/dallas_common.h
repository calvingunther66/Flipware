#pragma once

#include "protocol_dallas_base.h"

#include <one_wire/one_wire_host.h>
#include <one_wire/one_wire_slave.h>

#include <flipper_format/flipper_format.h>

#define DALLAS_COMMON_MANUFACTURER_NAME "Dallas"

#define DALLAS_COMMON_CMD_LEGACY_READ_ROM 0x0FU
#define DALLAS_COMMON_CMD_READ_ROM        0x33U
#define DALLAS_COMMON_CMD_MATCH_ROM       0x55U
#define DALLAS_COMMON_CMD_SKIP_ROM        0xCCU
#define DALLAS_COMMON_CMD_COND_SEARCH     0xECU
#define DALLAS_COMMON_CMD_SEARCH_ROM      0xF0U

#define DALLAS_COMMON_CMD_READ_SCRATCH  0xAAU
#define DALLAS_COMMON_CMD_WRITE_SCRATCH 0x0FU
#define DALLAS_COMMON_CMD_COPY_SCRATCH  0x55U

#define DALLAS_COMMON_CMD_READ_MEM 0xF0U

#define DALLAS_COMMON_CMD_OVERDRIVE_SKIP_ROM  0x3CU
#define DALLAS_COMMON_CMD_OVERDRIVE_MATCH_ROM 0x69U

typedef enum {
    DallasCommonCommandStateIdle,
    DallasCommonCommandStateRomCmd,
    DallasCommonCommandStateMemCmd,
} DallasCommonCommandState;

typedef union {
    struct {
        uint8_t family_code;
        uint8_t serial_number[6];
        uint8_t checksum;
    } fields;
    uint8_t bytes[8];
} DallasCommonRomData;

typedef struct {
    DallasCommonRomData rom_data;
    OneWireSlave* bus;
} DallasCommonRomProtocolData;

typedef struct {
    OneWireSlave* bus;
    DallasCommonCommandState command_state;
} DallasCommonMemProtocolState;

typedef bool (
    *DallasCommonEmulateReadMemFunc)(OneWireSlave* bus, const uint8_t* data, size_t data_size);

typedef union {
    struct {
        uint8_t address_lo;
        uint8_t address_hi;
        uint8_t status;
    } fields;
    uint8_t bytes[3];
} DallasCommonAddressRegs;

/* Standard(ish) iButton commands */
bool dallas_common_skip_rom(OneWireHost* host);

bool dallas_common_read_rom(OneWireHost* host, DallasCommonRomData* rom_data);

bool dallas_common_write_scratchpad(
    OneWireHost* host,
    uint16_t address,
    const uint8_t* data,
    size_t data_size);

bool dallas_common_read_scratchpad(
    OneWireHost* host,
    DallasCommonAddressRegs* regs,
    uint8_t* data,
    size_t data_size);

bool dallas_common_copy_scratchpad(
    OneWireHost* host,
    const DallasCommonAddressRegs* regs,
    uint32_t timeout_us);

bool dallas_common_read_mem(OneWireHost* host, uint16_t address, uint8_t* data, size_t data_size);

/* Combined operations */
bool dallas_common_write_mem(
    OneWireHost* host,
    uint32_t timeout_us,
    size_t page_size,
    const uint8_t* data,
    size_t data_size);

/* Emulation */
bool dallas_common_emulate_search_rom(OneWireSlave* bus, const DallasCommonRomData* rom_data);

bool dallas_common_emulate_read_rom(OneWireSlave* bus, const DallasCommonRomData* rom_data);

bool dallas_common_emulate_read_mem(OneWireSlave* bus, const uint8_t* data, size_t data_size);

/* Save & Load */
bool dallas_common_save_rom_data(FlipperFormat* ff, const DallasCommonRomData* rom_data);

bool dallas_common_load_rom_data(
    FlipperFormat* ff,
    uint32_t format_version,
    DallasCommonRomData* rom_data);

bool dallas_common_save_mem_data(
    FlipperFormat* ff,
    const DallasCommonRomData* rom_data,
    const char* mem_key,
    const uint8_t* mem_data,
    size_t mem_size);

bool dallas_common_load_mem_data(
    FlipperFormat* ff,
    uint32_t format_version,
    DallasCommonRomData* rom_data,
    const char* mem_key,
    uint8_t* mem_data,
    size_t mem_size);

/* Miscellaneous */
bool dallas_common_is_valid_crc(const DallasCommonRomData* rom_data);

void dallas_common_render_uid(FuriString* result, const DallasCommonRomData* rom_data);

void dallas_common_render_mem_data(FuriString* result, const uint8_t* mem_data, size_t mem_size);

void dallas_common_render_brief_data(
    FuriString* result,
    const DallasCommonRomData* rom_data,
    const uint8_t* mem_data,
    size_t mem_size,
    const char* mem_name);

void dallas_common_render_crc_error(FuriString* result, const DallasCommonRomData* rom_data);

void dallas_common_apply_edits(DallasCommonRomData* rom_data, uint8_t family_code);

/* Shared iButtonProtocolDallasBase callbacks (require DallasCommonRomData at offset 0) */
bool dallas_common_rom_read(OneWireHost* host, iButtonProtocolData* protocol_data);

void dallas_common_rom_emulate(
    OneWireSlave* bus,
    iButtonProtocolData* protocol_data,
    bool support_legacy_read_rom);

void dallas_common_rom_emulate_standard(OneWireSlave* bus, iButtonProtocolData* protocol_data);

void dallas_common_rom_emulate_legacy(OneWireSlave* bus, iButtonProtocolData* protocol_data);

bool dallas_common_rom_save(FlipperFormat* ff, const iButtonProtocolData* protocol_data);

bool dallas_common_rom_load(
    FlipperFormat* ff,
    uint32_t format_version,
    iButtonProtocolData* protocol_data);

void dallas_common_rom_render_uid(FuriString* result, const iButtonProtocolData* protocol_data);

void dallas_common_rom_render_brief_data(
    FuriString* result,
    const iButtonProtocolData* protocol_data);

void dallas_common_rom_render_error(FuriString* result, const iButtonProtocolData* protocol_data);

bool dallas_common_rom_is_valid(const iButtonProtocolData* protocol_data);

void dallas_common_rom_get_editable_data(
    iButtonEditableData* editable_data,
    iButtonProtocolData* protocol_data);

/* Shared memory-backed emulation helpers */
bool dallas_common_mem_reset_callback(
    DallasCommonMemProtocolState* state,
    bool is_short,
    bool support_overdrive);

bool dallas_common_mem_command_callback(
    DallasCommonMemProtocolState* state,
    const DallasCommonRomData* rom_data,
    const uint8_t* mem_data,
    size_t mem_size,
    uint8_t command,
    bool support_overdrive,
    bool continue_after_read_mem,
    DallasCommonEmulateReadMemFunc read_mem_cb);

void dallas_common_mem_emulate(
    OneWireSlave* bus,
    DallasCommonMemProtocolState* state,
    OneWireSlaveResetCallback reset_cb,
    OneWireSlaveCommandCallback command_cb,
    iButtonProtocolData* protocol_data);
