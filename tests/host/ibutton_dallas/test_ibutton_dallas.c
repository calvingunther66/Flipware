#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <furi.h>
#include <storage/storage.h>
#include <flipper_format/flipper_format.h>
#include <flipper_format/flipper_format_i.h>
#include <one_wire/maxim_crc.h>
#include <one_wire/one_wire_host.h>
#include <one_wire/one_wire_slave.h>
#include <toolbox/stream/stream.h>
#include <toolbox/stream/buffered_file_stream.h>

#include <ibutton/protocols/dallas/dallas_common.h>
#include <ibutton/protocols/dallas/protocol_ds1420.h>
#include <ibutton/protocols/dallas/protocol_ds1971.h>
#include <ibutton/protocols/dallas/protocol_ds1990.h>
#include <ibutton/protocols/dallas/protocol_ds1992.h>
#include <ibutton/protocols/dallas/protocol_ds1996.h>
#include <ibutton/protocols/dallas/protocol_ds_generic.h>

/* Stubs for unused buffered_file_stream symbols referenced by flipper_format.c */
Stream* buffered_file_stream_alloc(Storage* storage) {
    UNUSED(storage);
    return NULL;
}
bool buffered_file_stream_open(
    Stream* stream,
    const char* path,
    FS_AccessMode access_mode,
    FS_OpenMode open_mode) {
    UNUSED(stream);
    UNUSED(path);
    UNUSED(access_mode);
    UNUSED(open_mode);
    return false;
}
bool buffered_file_stream_close(Stream* stream) {
    UNUSED(stream);
    return false;
}
bool file_stream_open(
    Stream* stream,
    const char* path,
    FS_AccessMode access_mode,
    FS_OpenMode open_mode) {
    UNUSED(stream);
    UNUSED(path);
    UNUSED(access_mode);
    UNUSED(open_mode);
    return false;
}
Stream* file_stream_alloc(Storage* storage) {
    UNUSED(storage);
    return NULL;
}
bool file_stream_close(Stream* stream) {
    UNUSED(stream);
    return false;
}

void furi_delay_us(uint32_t microseconds) {
    UNUSED(microseconds);
}

size_t memmgr_heap_get_max_free_block(void) {
    return 65536U;
}

/* Mock OneWireHost */
struct OneWireHost {
    bool reset_ok;
    bool overdrive;
    uint8_t rx_buf[16384];
    size_t rx_len;
    size_t rx_pos;
    uint8_t tx_buf[256];
    size_t tx_len;
};

bool onewire_host_reset(OneWireHost* host) {
    return host->reset_ok;
}

bool onewire_host_read_bit(OneWireHost* host) {
    UNUSED(host);
    return false;
}

uint8_t onewire_host_read(OneWireHost* host) {
    assert(host->rx_pos < host->rx_len);
    return host->rx_buf[host->rx_pos++];
}

void onewire_host_read_bytes(OneWireHost* host, uint8_t* buffer, uint16_t count) {
    assert(host->rx_pos + count <= host->rx_len);
    memcpy(buffer, host->rx_buf + host->rx_pos, count);
    host->rx_pos += count;
}

void onewire_host_write(OneWireHost* host, uint8_t value) {
    assert(host->tx_len < sizeof(host->tx_buf));
    host->tx_buf[host->tx_len++] = value;
}

void onewire_host_write_bytes(OneWireHost* host, const uint8_t* buffer, uint16_t count) {
    for(uint16_t i = 0; i < count; ++i) {
        onewire_host_write(host, buffer[i]);
    }
}

void onewire_host_set_overdrive(OneWireHost* host, bool set) {
    host->overdrive = set;
}

/* Mock OneWireSlave */
struct OneWireSlave {
    OneWireSlaveResetCallback reset_cb;
    void* reset_ctx;
    OneWireSlaveCommandCallback cmd_cb;
    void* cmd_ctx;

    bool overdrive;
    int set_overdrive_calls;
    bool send_ok;
    bool recv_ok;

    uint8_t rx_buf[64];
    size_t rx_len;
    size_t rx_pos;

    uint8_t tx_buf[16384];
    size_t tx_len;

    int send_bit_calls;
};

void onewire_slave_set_reset_callback(
    OneWireSlave* bus,
    OneWireSlaveResetCallback callback,
    void* context) {
    bus->reset_cb = callback;
    bus->reset_ctx = context;
}

void onewire_slave_set_command_callback(
    OneWireSlave* bus,
    OneWireSlaveCommandCallback callback,
    void* context) {
    bus->cmd_cb = callback;
    bus->cmd_ctx = context;
}

void onewire_slave_set_overdrive(OneWireSlave* bus, bool set) {
    bus->overdrive = set;
    bus->set_overdrive_calls++;
}

bool onewire_slave_send_bit(OneWireSlave* bus, bool value) {
    UNUSED(value);
    bus->send_bit_calls++;
    return bus->send_ok;
}

bool onewire_slave_receive_bit(OneWireSlave* bus) {
    UNUSED(bus);
    return false;
}

bool onewire_slave_send(OneWireSlave* bus, const uint8_t* data, size_t data_size) {
    if(!bus->send_ok) return false;
    assert(bus->tx_len + data_size <= sizeof(bus->tx_buf));
    memcpy(bus->tx_buf + bus->tx_len, data, data_size);
    bus->tx_len += data_size;
    return true;
}

bool onewire_slave_receive(OneWireSlave* bus, uint8_t* data, size_t data_size) {
    if(!bus->recv_ok || bus->rx_pos + data_size > bus->rx_len) return false;
    memcpy(data, bus->rx_buf + bus->rx_pos, data_size);
    bus->rx_pos += data_size;
    return true;
}

static void make_rom(uint8_t rom[8], uint8_t family_code, uint8_t seed) {
    rom[0] = family_code;
    for(size_t i = 1; i < 7; ++i) {
        rom[i] = (uint8_t)(seed + i);
    }
    rom[7] = maxim_crc8(rom, 7, MAXIM_CRC8_INIT);
}

static void test_rom_only_protocol(
    const iButtonProtocolDallasBase* proto,
    uint8_t expected_family,
    bool expect_legacy_read_rom,
    bool is_generic) {
    uint8_t* data = calloc(1, proto->data_size);
    assert(data != NULL);

    uint8_t rom[8];
    make_rom(rom, is_generic ? 0x5AU : expected_family, 0x10U);

    /* read */
    OneWireHost host = {0};
    host.reset_ok = true;
    memcpy(host.rx_buf, rom, sizeof(rom));
    host.rx_len = sizeof(rom);
    assert(proto->read(&host, data));
    assert(host.tx_len == 1 && host.tx_buf[0] == DALLAS_COMMON_CMD_READ_ROM);

    /* editable data */
    iButtonEditableData ed = {0};
    proto->get_editable_data(&ed, data);
    assert(ed.size == 8);
    assert(memcmp(ed.ptr, rom, 8) == 0);

    /* render_uid & render_brief_data */
    FuriString* uid = furi_string_alloc();
    FuriString* brief = furi_string_alloc();
    FuriString* expected = furi_string_alloc();

    proto->render_uid(uid, data);
    furi_string_printf(
        expected,
        "ID: %02X %02X %02X %02X %02X %02X %02X %02X ",
        rom[0],
        rom[1],
        rom[2],
        rom[3],
        rom[4],
        rom[5],
        rom[6],
        rom[7]);
    assert(strcmp(furi_string_get_cstr(uid), furi_string_get_cstr(expected)) == 0);

    proto->render_brief_data(brief, data);
    if(is_generic) {
        assert(strcmp(furi_string_get_cstr(brief), furi_string_get_cstr(expected)) == 0);
    } else {
        furi_string_cat_printf(expected, "\nFamily Code: %02X\n", rom[0]);
        assert(strcmp(furi_string_get_cstr(brief), furi_string_get_cstr(expected)) == 0);
    }

    /* save & load v2 */
    FlipperFormat* ff = flipper_format_string_alloc();
    assert(proto->save(ff, data));
    assert(flipper_format_rewind(ff));
    assert(flipper_format_key_exist(ff, "Rom Data"));

    uint8_t* loaded = calloc(1, proto->data_size);
    assert(flipper_format_rewind(ff));
    assert(proto->load(ff, 2, loaded));
    iButtonEditableData loaded_ed = {0};
    proto->get_editable_data(&loaded_ed, loaded);
    assert(memcmp(loaded_ed.ptr, rom, 8) == 0);
    flipper_format_free(ff);

    /* load v1 ("Data") */
    ff = flipper_format_string_alloc();
    assert(flipper_format_write_hex(ff, "Data", rom, 8));
    assert(flipper_format_rewind(ff));
    memset(loaded, 0, proto->data_size);
    assert(proto->load(ff, 1, loaded));
    proto->get_editable_data(&loaded_ed, loaded);
    assert(memcmp(loaded_ed.ptr, rom, 8) == 0);
    flipper_format_free(ff);
    free(loaded);

    /* emulate: reset + READ_ROM + legacy 0x0F + SEARCH_ROM */
    OneWireSlave bus = {0};
    bus.send_ok = true;
    bus.recv_ok = true;
    proto->emulate(&bus, data);
    assert(bus.reset_cb != NULL && bus.cmd_cb != NULL);

    /* Short reset rejected, overdrive untouched */
    assert(!bus.reset_cb(true, bus.reset_ctx));
    assert(bus.set_overdrive_calls == 0);
    /* Normal reset accepted, overdrive cleared */
    assert(bus.reset_cb(false, bus.reset_ctx));
    assert(bus.set_overdrive_calls == 1 && !bus.overdrive);

    /* 0x33 READ_ROM */
    assert(!bus.cmd_cb(DALLAS_COMMON_CMD_READ_ROM, bus.cmd_ctx));
    assert(bus.tx_len == 8 && memcmp(bus.tx_buf, rom, 8) == 0);

    /* 0x0F legacy READ_ROM */
    bus.tx_len = 0;
    assert(!bus.cmd_cb(DALLAS_COMMON_CMD_LEGACY_READ_ROM, bus.cmd_ctx));
    if(expect_legacy_read_rom) {
        assert(bus.tx_len == 8 && memcmp(bus.tx_buf, rom, 8) == 0);
    } else {
        assert(bus.tx_len == 0);
    }

    /* 0xF0 SEARCH_ROM */
    bus.send_bit_calls = 0;
    assert(!bus.cmd_cb(DALLAS_COMMON_CMD_SEARCH_ROM, bus.cmd_ctx));
    assert(bus.send_bit_calls == 128);

    /* is_valid, render_error, apply_edits */
    assert(proto->is_valid(data));
    FuriString* err = furi_string_alloc();
    proto->render_error(err, data);
    assert(furi_string_size(err) == 0);

    ed.ptr[0] = 0xAAU;
    ed.ptr[7] ^= 0xFFU;
    if(is_generic) {
        assert(proto->is_valid(data));
        proto->render_error(err, data);
        assert(furi_string_size(err) == 0);
        proto->apply_edits(data);
        assert(ed.ptr[0] == 0xAAU);
        assert(ed.ptr[7] == (uint8_t)(rom[7] ^ 0xFFU));
    } else {
        assert(!proto->is_valid(data));
        proto->render_error(err, data);
        assert(furi_string_start_with_str(err, "\e#CRC Error\e#\n"));
        proto->apply_edits(data);
        assert(ed.ptr[0] == expected_family);
        assert(ed.ptr[7] == rom[7]);
        assert(proto->is_valid(data));
    }

    furi_string_free(err);
    furi_string_free(expected);
    furi_string_free(brief);
    furi_string_free(uid);
    free(data);
}

static void test_mem_protocol(
    const iButtonProtocolDallasBase* proto,
    uint8_t expected_family,
    size_t mem_size,
    const char* mem_key,
    const char* brief_mem_line,
    bool support_overdrive,
    bool addr_8bit) {
    uint8_t* data = calloc(1, proto->data_size);
    assert(data != NULL);

    uint8_t rom[8];
    make_rom(rom, expected_family, 0x30U);
    uint8_t* mem = malloc(mem_size);
    assert(mem != NULL);
    for(size_t i = 0; i < mem_size; ++i) {
        mem[i] = (uint8_t)((i * 7U + 3U) & 0xFFU);
    }

    /* Load v2 (and reject v1) */
    FlipperFormat* ff = flipper_format_string_alloc();
    assert(flipper_format_write_hex(ff, "Data", rom, 8));
    assert(flipper_format_rewind(ff));
    assert(!proto->load(ff, 1, data));
    flipper_format_free(ff);

    ff = flipper_format_string_alloc();
    assert(flipper_format_write_hex(ff, "Rom Data", rom, 8));
    assert(flipper_format_write_hex(ff, mem_key, mem, mem_size));
    assert(flipper_format_rewind(ff));
    assert(proto->load(ff, 2, data));
    flipper_format_free(ff);

    /* Save and reload round-trip */
    ff = flipper_format_string_alloc();
    assert(proto->save(ff, data));
    assert(flipper_format_rewind(ff));
    assert(flipper_format_key_exist(ff, "Rom Data"));
    assert(flipper_format_key_exist(ff, mem_key));

    uint8_t* reloaded = calloc(1, proto->data_size);
    assert(flipper_format_rewind(ff));
    assert(proto->load(ff, 2, reloaded));
    flipper_format_free(ff);

    /* render_uid, render_brief_data, render_data */
    FuriString* str = furi_string_alloc();
    FuriString* expected = furi_string_alloc();

    proto->render_uid(str, reloaded);
    furi_string_printf(
        expected,
        "ID: %02X %02X %02X %02X %02X %02X %02X %02X ",
        rom[0],
        rom[1],
        rom[2],
        rom[3],
        rom[4],
        rom[5],
        rom[6],
        rom[7]);
    assert(strcmp(furi_string_get_cstr(str), furi_string_get_cstr(expected)) == 0);

    furi_string_reset(str);
    proto->render_brief_data(str, reloaded);
    furi_string_cat_printf(expected, "\nFamily Code: %02X\n%s", rom[0], brief_mem_line);
    assert(strcmp(furi_string_get_cstr(str), furi_string_get_cstr(expected)) == 0);

    furi_string_reset(str);
    proto->render_data(str, reloaded);
    assert(furi_string_start_with_str(str, "\e#Memory Data\n--------------------\n"));

    /* Emulation: reset, overdrive, ROM cmd -> READ_MEM */
    OneWireSlave bus = {0};
    bus.send_ok = true;
    bus.recv_ok = true;
    proto->emulate(&bus, reloaded);
    assert(bus.reset_cb != NULL && bus.cmd_cb != NULL);

    /* Short reset behavior */
    if(support_overdrive) {
        assert(bus.reset_cb(true, bus.reset_ctx));
        assert(bus.overdrive);
    } else {
        assert(!bus.reset_cb(true, bus.reset_ctx));
        assert(bus.set_overdrive_calls == 0);
    }

    /* Normal reset -> Idle */
    assert(bus.reset_cb(false, bus.reset_ctx));
    assert(!bus.overdrive);

    /* OVERDRIVE_SKIP_ROM */
    bool od_skip = bus.cmd_cb(DALLAS_COMMON_CMD_OVERDRIVE_SKIP_ROM, bus.cmd_ctx);
    assert(od_skip == support_overdrive);
    assert(bus.overdrive == support_overdrive);

    /* Normal reset -> SKIP_ROM -> READ_MEM from offset 4 */
    assert(bus.reset_cb(false, bus.reset_ctx));
    assert(bus.cmd_cb(DALLAS_COMMON_CMD_SKIP_ROM, bus.cmd_ctx));

    bus.rx_pos = 0;
    bus.tx_len = 0;
    if(addr_8bit) {
        bus.rx_buf[0] = 0x04U;
        bus.rx_len = 1;
    } else {
        bus.rx_buf[0] = 0x04U;
        bus.rx_buf[1] = 0x00U;
        bus.rx_len = 2;
    }

    const bool read_mem_ret = bus.cmd_cb(DALLAS_COMMON_CMD_READ_MEM, bus.cmd_ctx);
    assert(read_mem_ret == support_overdrive);
    assert(bus.tx_len == mem_size - 4U);
    assert(memcmp(bus.tx_buf, mem + 4U, mem_size - 4U) == 0);

    /* Third command in MemCmd state returns false */
    assert(!bus.cmd_cb(DALLAS_COMMON_CMD_READ_MEM, bus.cmd_ctx));

    /* CRC validation, render_error, apply_edits */
    assert(proto->is_valid(reloaded));
    iButtonEditableData ed = {0};
    proto->get_editable_data(&ed, reloaded);
    assert(ed.size == 8);
    ed.ptr[0] = 0xFFU;
    ed.ptr[7] ^= 0xFFU;
    assert(!proto->is_valid(reloaded));

    furi_string_reset(str);
    proto->render_error(str, reloaded);
    assert(furi_string_start_with_str(str, "\e#CRC Error\e#\n"));

    proto->apply_edits(reloaded);
    assert(ed.ptr[0] == expected_family);
    assert(ed.ptr[7] == rom[7]);
    assert(proto->is_valid(reloaded));

    furi_string_free(expected);
    furi_string_free(str);
    free(reloaded);
    free(mem);
    free(data);
}

int main(void) {
    test_rom_only_protocol(&ibutton_protocol_ds1990, 0x01U, true, false);
    test_rom_only_protocol(&ibutton_protocol_ds1420, 0x81U, true, false);
    test_rom_only_protocol(&ibutton_protocol_ds_generic, 0x00U, false, true);

    test_mem_protocol(
        &ibutton_protocol_ds1992, 0x08U, 128U, "Sram Data", "SRAM: 1 Kbit\n", false, false);
    test_mem_protocol(
        &ibutton_protocol_ds1996, 0x0CU, 8192U, "Sram Data", "SRAM: 64 Kbit\n", true, false);
    test_mem_protocol(
        &ibutton_protocol_ds1971, 0x14U, 32U, "Eeprom Data", "EEPROM: 256 bit\n", false, true);

    printf("All Dallas iButton protocol host tests passed.\n");
    return 0;
}
