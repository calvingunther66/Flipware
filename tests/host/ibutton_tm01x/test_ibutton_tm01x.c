#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <furi.h>
#include <furi_hal.h>
#include <furi_hal_ibutton.h>
#include <furi_hal_resources.h>
#include <furi_hal_rfid.h>
#include <bit_lib/bit_lib.h>
#include <one_wire/one_wire_host.h>
#include <power/power_service/power.h>
#include <toolbox/level_duration.h>
#include <toolbox/protocols/protocol_dict.h>

#include <ibutton/ibutton_key.h>
#include <ibutton/ibutton_key_i.h>
#include <ibutton/ibutton_protocols.h>
#include <ibutton/ibutton_worker_i.h>
#include <ibutton/ibutton_write_targets.h>
#include <ibutton/protocols/blanks/tm01x.h>
#include <ibutton/protocols/misc/protocol_group_misc.h>
#include <ibutton/protocols/misc/protocol_group_misc_defs.h>

/* =========================================================================
 * Mock hardware & RTOS state
 * ========================================================================= */

const GpioPin gpio_ibutton = {.pin = 1};

static MockDwtRegs g_dwt = {.CYCCNT = 0};
MockDwtRegs* DWT = &g_dwt;

static int g_critical_depth = 0;
static uint32_t g_tick = 0;

FuriCriticalSectionInfo furi_critical_enter_mock(void) {
    g_critical_depth++;
    return (FuriCriticalSectionInfo){.level = g_critical_depth};
}

void furi_critical_exit_mock(FuriCriticalSectionInfo info) {
    assert(g_critical_depth == info.level);
    g_critical_depth--;
}

void furi_delay_us(uint32_t microseconds) {
    (void)microseconds;
}

void furi_delay_ms(uint32_t milliseconds) {
    (void)milliseconds;
}

uint32_t furi_get_tick(void) {
    return g_tick;
}

uint32_t furi_hal_cortex_instructions_per_microsecond(void) {
    return 64;
}

/* =========================================================================
 * Power & Record stubs (for ibutton_worker_modes.c)
 * ========================================================================= */

struct Power {
    int dummy;
};
static struct Power g_power;
static bool g_otg_enabled = false;
static int g_otg_enable_count = 0;
static int g_otg_disable_count = 0;

void* furi_record_open(const char* name) {
    assert(strcmp(name, RECORD_POWER) == 0);
    return &g_power;
}

void furi_record_close(const char* name) {
    assert(strcmp(name, RECORD_POWER) == 0);
}

void power_enable_otg(Power* power, bool enable) {
    (void)power;
    g_otg_enabled = enable;
    if(enable) {
        g_otg_enable_count++;
    } else {
        g_otg_disable_count++;
    }
}

/* =========================================================================
 * FlipperFormat stubs (unused in these tests, required to link)
 * ========================================================================= */

bool flipper_format_write_hex(
    FlipperFormat* flipper_format,
    const char* key,
    const uint8_t* data,
    uint32_t data_size) {
    (void)flipper_format;
    (void)key;
    (void)data;
    (void)data_size;
    return false;
}

bool flipper_format_read_hex(
    FlipperFormat* flipper_format,
    const char* key,
    uint8_t* data,
    uint32_t data_size) {
    (void)flipper_format;
    (void)key;
    (void)data;
    (void)data_size;
    return false;
}

/* =========================================================================
 * FuriStreamBuffer mock (ring buffer of bytes)
 * ========================================================================= */

struct FuriStreamBuffer {
    uint8_t* buf;
    size_t cap;
    size_t head;
    size_t tail;
    size_t count;
};

FuriStreamBuffer* furi_stream_buffer_alloc(size_t size, size_t trigger_level) {
    (void)trigger_level;
    FuriStreamBuffer* sb = malloc(sizeof(FuriStreamBuffer));
    sb->buf = malloc(size);
    sb->cap = size;
    sb->head = 0;
    sb->tail = 0;
    sb->count = 0;
    return sb;
}

void furi_stream_buffer_free(FuriStreamBuffer* sb) {
    free(sb->buf);
    free(sb);
}

size_t furi_stream_buffer_send(
    FuriStreamBuffer* sb,
    const void* data,
    size_t length,
    uint32_t timeout) {
    (void)timeout;
    if(sb->count + length > sb->cap) return 0;
    const uint8_t* p = data;
    for(size_t i = 0; i < length; i++) {
        sb->buf[sb->tail] = p[i];
        sb->tail = (sb->tail + 1) % sb->cap;
    }
    sb->count += length;
    return length;
}

size_t
    furi_stream_buffer_receive(FuriStreamBuffer* sb, void* data, size_t length, uint32_t timeout) {
    (void)timeout;
    if(sb->count < length) {
        /* Advance tick past timeout when stream is drained */
        g_tick += 200;
        return 0;
    }
    uint8_t* p = data;
    for(size_t i = 0; i < length; i++) {
        p[i] = sb->buf[sb->head];
        sb->head = (sb->head + 1) % sb->cap;
    }
    sb->count -= length;
    return length;
}

/* =========================================================================
 * Simulated TM01x blank + OneWireHost mock
 * ========================================================================= */

typedef enum {
    MockTm01xStateIdle,
    MockTm01xStateWaitWriteFlagBit,
    MockTm01xStateWriteRom,
    MockTm01xStateReadRom,
    MockTm01xStateWaitFinalizeBit,
    MockTm01xStateUnlockByte2,
    MockTm01xStateUnlockMode,
} MockTm01xState;

struct OneWireHost {
    const GpioPin* pin;
};

static struct {
    bool present;
    bool timings_tm01x;
    bool bus_started;
    int start_count;
    int stop_count;
    int ibutton_pin_reset_count;
    int rfid_pins_reset_count;
    bool stop_before_comp_start;
    bool pins_reset_before_comp_start;

    MockTm01xState state;
    bool write_flag_armed;
    bool finalized;
    uint8_t finalize_cmd;
    bool read_rom_after_finalize;
    bool corrupt_readback;
    bool refuse_unlock;
    int unlock_verify_delay_resets;
    int unlock_attempts_seen;
    uint8_t last_unlock_cmd;

    uint8_t written_bits[64];
    size_t written_bit_count;
    uint8_t stored_rom[8];
    size_t read_byte_idx;
} g_tm01x;

static void mock_tm01x_reset_state(void) {
    memset(&g_tm01x, 0, sizeof(g_tm01x));
    g_tm01x.present = true;
    g_tick = 0;
    g_dwt.CYCCNT = 0;
    g_otg_enabled = false;
    g_otg_enable_count = 0;
    g_otg_disable_count = 0;
}

OneWireHost* onewire_host_alloc(const GpioPin* gpio_pin) {
    OneWireHost* host = malloc(sizeof(OneWireHost));
    host->pin = gpio_pin;
    return host;
}

void onewire_host_free(OneWireHost* host) {
    free(host);
}

void onewire_host_start(OneWireHost* host) {
    (void)host;
    g_tm01x.bus_started = true;
    g_tm01x.start_count++;
}

void onewire_host_stop(OneWireHost* host) {
    (void)host;
    g_tm01x.bus_started = false;
    g_tm01x.stop_count++;
}

void onewire_host_set_timings_tm01x(OneWireHost* host) {
    (void)host;
    g_tm01x.timings_tm01x = true;
}

bool onewire_host_reset(OneWireHost* host) {
    (void)host;
    g_tm01x.state = MockTm01xStateIdle;
    if(!g_tm01x.present || g_tm01x.finalized) {
        return false;
    }
    if(g_tm01x.unlock_verify_delay_resets > 0) {
        g_tm01x.unlock_verify_delay_resets--;
        return false;
    }
    return true;
}

void onewire_host_write(OneWireHost* host, uint8_t value) {
    (void)host;
    if(g_tm01x.state == MockTm01xStateUnlockByte2) {
        assert(value == 0x74);
        g_tm01x.state = MockTm01xStateUnlockMode;
        return;
    }
    if(g_tm01x.state == MockTm01xStateUnlockMode) {
        assert(value == 0xCA || value == 0xCB);
        g_tm01x.unlock_attempts_seen++;
        g_tm01x.last_unlock_cmd = value;
        if(g_tm01x.finalized && !g_tm01x.refuse_unlock && value == g_tm01x.finalize_cmd) {
            g_tm01x.finalized = false;
        }
        g_tm01x.state = MockTm01xStateIdle;
        return;
    }
    if(value == 0xD2) {
        g_tm01x.state = MockTm01xStateUnlockByte2;
        return;
    }
    if(g_tm01x.finalized) {
        if(value == 0x33) g_tm01x.read_rom_after_finalize = true;
        return;
    }
    if(value == 0xC1) {
        g_tm01x.state = MockTm01xStateWaitWriteFlagBit;
    } else if(value == 0xC5) {
        assert(g_tm01x.write_flag_armed);
        g_tm01x.state = MockTm01xStateWriteRom;
        g_tm01x.written_bit_count = 0;
        memset(g_tm01x.written_bits, 0, sizeof(g_tm01x.written_bits));
        memset(g_tm01x.stored_rom, 0, sizeof(g_tm01x.stored_rom));
    } else if(value == 0x33) {
        g_tm01x.state = MockTm01xStateReadRom;
        g_tm01x.read_byte_idx = 0;
    } else if(value == 0xCA || value == 0xCB) {
        g_tm01x.state = MockTm01xStateWaitFinalizeBit;
        g_tm01x.finalize_cmd = value;
    } else {
        assert(false && "Unexpected TM01x command");
    }
}

void onewire_host_write_bit(OneWireHost* host, bool value) {
    (void)host;
    if(g_tm01x.state == MockTm01xStateWaitWriteFlagBit) {
        assert(value == true);
        g_tm01x.write_flag_armed = true;
        g_tm01x.state = MockTm01xStateIdle;
    } else if(g_tm01x.state == MockTm01xStateWriteRom) {
        assert(g_tm01x.written_bit_count < 64);
        size_t idx = g_tm01x.written_bit_count++;
        g_tm01x.written_bits[idx] = value ? 1 : 0;
        /* TM01x shifts bits in LSB-first per byte as read back by 0x33 */
        if(value) {
            g_tm01x.stored_rom[idx / 8] |= (uint8_t)(1U << (idx % 8));
        }
    } else if(g_tm01x.state == MockTm01xStateWaitFinalizeBit) {
        assert(value == true);
        g_tm01x.finalized = true;
        g_tm01x.state = MockTm01xStateIdle;
    } else {
        assert(false && "Unexpected write_bit state");
    }
}

uint8_t onewire_host_read(OneWireHost* host) {
    (void)host;
    assert(g_tm01x.state == MockTm01xStateReadRom);
    assert(g_tm01x.read_byte_idx < 8);
    uint8_t b = g_tm01x.stored_rom[g_tm01x.read_byte_idx++];
    if(g_tm01x.corrupt_readback && g_tm01x.read_byte_idx == 1) {
        b ^= 0xFF;
    }
    return b;
}

void onewire_host_read_bytes(OneWireHost* host, uint8_t* buffer, uint16_t count) {
    for(uint16_t i = 0; i < count; i++) {
        buffer[i] = onewire_host_read(host);
    }
}

/* =========================================================================
 * Comparator / RFID / iButton pin mocks
 * ========================================================================= */

typedef enum {
    MockCompModeNone,
    MockCompModeCyfral,
    MockCompModeMetakom,
} MockCompMode;

static struct {
    MockCompMode mode;
    uint16_t cyfral_data;
    uint32_t metakom_data;
    FuriHalRfidCompCallback cb;
    void* ctx;
    int comp_start_count;
    int comp_stop_count;
} g_comp;

static void mock_comp_reset(void) {
    memset(&g_comp, 0, sizeof(g_comp));
}

void furi_hal_ibutton_pin_configure(void) {
}

void furi_hal_ibutton_pin_reset(void) {
    g_tm01x.ibutton_pin_reset_count++;
}

void furi_hal_ibutton_pin_write(bool state) {
    (void)state;
}

void furi_hal_ibutton_emulate_start(
    uint32_t period,
    FuriHalIbuttonEmulateCallback callback,
    void* context) {
    (void)period;
    (void)callback;
    (void)context;
}

void furi_hal_ibutton_emulate_set_next(uint32_t period) {
    (void)period;
}

void furi_hal_ibutton_emulate_stop(void) {
}

void furi_hal_rfid_pins_reset(void) {
    g_tm01x.rfid_pins_reset_count++;
}

void furi_hal_rfid_pin_pull_pulldown(void) {
}

void furi_hal_rfid_comp_set_callback(FuriHalRfidCompCallback callback, void* context) {
    g_comp.cb = callback;
    g_comp.ctx = context;
}

static void feed_encoded_waveform_to_comparator(void) {
    if(!g_comp.cb || g_comp.mode == MockCompModeNone) return;

    ProtocolDict* enc_dict =
        protocol_dict_alloc(ibutton_protocols_misc_dict, iButtonProtocolMiscMax);
    size_t proto_idx = 0;
    size_t steps = 0;

    if(g_comp.mode == MockCompModeCyfral) {
        proto_idx = iButtonProtocolMiscCyfral;
        protocol_dict_set_data(
            enc_dict, proto_idx, (const uint8_t*)&g_comp.cyfral_data, sizeof(g_comp.cyfral_data));
        steps = 9 * 4 * 2 * 4; /* 4 full Cyfral frames */
    } else if(g_comp.mode == MockCompModeMetakom) {
        proto_idx = iButtonProtocolMiscMetakom;
        protocol_dict_set_data(
            enc_dict, proto_idx, (const uint8_t*)&g_comp.metakom_data, sizeof(g_comp.metakom_data));
        steps = (1 + 3 * 2 + 32 * 2) * 4; /* 4 full Metakom frames */
    }

    protocol_dict_encoder_start(enc_dict, proto_idx);
    size_t skip = (g_comp.mode == MockCompModeCyfral) ? 7 : 0;
    bool have_pending = false;
    bool pending_level = false;
    uint32_t pending_dur = 0;

    for(size_t i = 0; i < steps; i++) {
        LevelDuration ld = protocol_dict_encoder_yield(enc_dict, proto_idx);
        if(i < skip) continue;
        bool lvl = level_duration_get_level(ld);
        uint32_t dur = level_duration_get_duration(ld);
        if(have_pending && lvl == pending_level) {
            pending_dur += dur;
        } else {
            if(have_pending) {
                g_dwt.CYCCNT += pending_dur;
                g_comp.cb(pending_level, g_comp.ctx);
            }
            have_pending = true;
            pending_level = lvl;
            pending_dur = dur;
        }
    }
    if(have_pending) {
        g_dwt.CYCCNT += pending_dur;
        g_comp.cb(pending_level, g_comp.ctx);
    }

    protocol_dict_free(enc_dict);
}

void furi_hal_rfid_comp_start(void) {
    g_comp.comp_start_count++;
    g_tm01x.stop_before_comp_start = (!g_tm01x.bus_started && g_tm01x.stop_count > 0);
    g_tm01x.pins_reset_before_comp_start =
        (g_tm01x.ibutton_pin_reset_count > 0 && g_tm01x.rfid_pins_reset_count > 0);
    feed_encoded_waveform_to_comparator();
}

void furi_hal_rfid_comp_stop(void) {
    g_comp.comp_stop_count++;
}

/* =========================================================================
 * Worker / Protocols bridge for ibutton_worker_modes.c test
 * ========================================================================= */

struct iButtonProtocols {
    iButtonProtocolGroupData* misc_group;
};

static iButtonWorkerMode g_switched_mode = iButtonWorkerModeWriteId;

void ibutton_worker_switch_mode(iButtonWorker* worker, iButtonWorkerMode mode) {
    worker->mode_index = mode;
    g_switched_mode = mode;
}

bool ibutton_protocols_read(iButtonProtocols* protocols, iButtonKey* key) {
    iButtonProtocolLocalId local_id = iButtonProtocolIdInvalid;
    iButtonProtocolData* data = ibutton_key_get_protocol_data(key);
    if(ibutton_protocol_group_misc.read(protocols->misc_group, data, &local_id)) {
        ibutton_key_set_protocol_id(key, local_id);
        return true;
    }
    ibutton_key_set_protocol_id(key, iButtonProtocolIdInvalid);
    return false;
}

size_t ibutton_protocols_get_max_data_size(iButtonProtocols* protocols) {
    return ibutton_protocol_group_misc.get_max_data_size(protocols->misc_group);
}

iButtonProtocolId ibutton_protocols_get_id_by_name(iButtonProtocols* protocols, const char* name) {
    iButtonProtocolLocalId local_id = iButtonProtocolIdInvalid;
    if(ibutton_protocol_group_misc.get_id_by_name(protocols->misc_group, &local_id, name)) {
        return local_id;
    }
    return iButtonProtocolIdInvalid;
}

void ibutton_protocols_emulate_start(iButtonProtocols* protocols, iButtonKey* key) {
    (void)protocols;
    (void)key;
}

void ibutton_protocols_emulate_stop(iButtonProtocols* protocols, iButtonKey* key) {
    (void)protocols;
    (void)key;
}

bool ibutton_protocols_write_copy(iButtonProtocols* protocols, iButtonKey* key) {
    (void)protocols;
    (void)key;
    return false;
}

iButtonWriteTargetMask
    ibutton_protocols_get_write_targets(iButtonProtocols* protocols, iButtonKey* key) {
    return ibutton_protocol_group_misc.get_write_targets(
        protocols->misc_group, ibutton_key_get_protocol_id(key));
}

bool ibutton_protocols_write_id_targets(
    iButtonProtocols* protocols,
    iButtonKey* key,
    const iButtonWriteTargetContext* write_ctx) {
    return ibutton_protocol_group_misc.write_id(
        protocols->misc_group,
        ibutton_key_get_protocol_data(key),
        ibutton_key_get_protocol_id(key),
        write_ctx);
}

/* =========================================================================
 * Target callback recorder
 * ========================================================================= */

typedef struct {
    int calls;
    iButtonWriteTarget last_target;
    bool called_in_critical;
} TargetCbRecorder;

static void record_target_cb(iButtonWriteTarget target, void* context) {
    TargetCbRecorder* rec = context;
    rec->calls++;
    rec->last_target = target;
    if(g_critical_depth != 0) rec->called_in_critical = true;
}

/* =========================================================================
 * Unit tests
 * ========================================================================= */

static void test_tm01x_write_cyfral_protocol(void) {
    mock_tm01x_reset_state();
    OneWireHost* host = onewire_host_alloc(&gpio_ibutton);

    const uint32_t code = 0xDEADBEEF;
    assert(tm01x_write_cyfral(host, code) == true);
    assert(g_tm01x.timings_tm01x == true);
    assert(g_tm01x.written_bit_count == 36);
    assert(g_tm01x.finalized == true);
    assert(g_tm01x.finalize_cmd == 0xCA);
    assert(g_tm01x.read_rom_after_finalize == false);

    /* Verify exact 36-bit inverted MSB-first sequence: prefix 0x1 + code */
    const uint64_t expected_36 = ((uint64_t)0x01U << 32) | (uint64_t)code;
    for(size_t i = 0; i < 36; i++) {
        bool expected_bit = !((expected_36 >> (35 - i)) & 1U);
        assert((g_tm01x.written_bits[i] != 0) == expected_bit);
    }

    onewire_host_free(host);
}

static void test_tm01x_write_metakom_protocol(void) {
    mock_tm01x_reset_state();
    OneWireHost* host = onewire_host_alloc(&gpio_ibutton);

    const uint32_t code = 0xAA5533CC;
    assert(tm01x_write_metakom(host, code) == true);
    assert(g_tm01x.timings_tm01x == true);
    assert(g_tm01x.written_bit_count == 36);
    assert(g_tm01x.finalized == true);
    assert(g_tm01x.finalize_cmd == 0xCB);
    assert(g_tm01x.read_rom_after_finalize == false);

    /* Verify exact 36-bit inverted MSB-first sequence: prefix 0x2 + code */
    const uint64_t expected_36 = ((uint64_t)0x02U << 32) | (uint64_t)code;
    for(size_t i = 0; i < 36; i++) {
        bool expected_bit = !((expected_36 >> (35 - i)) & 1U);
        assert((g_tm01x.written_bits[i] != 0) == expected_bit);
    }

    onewire_host_free(host);
}

static void test_tm01x_write_prefinalize_verify_failure_does_not_finalize(void) {
    OneWireHost* host = onewire_host_alloc(&gpio_ibutton);

    mock_tm01x_reset_state();
    g_tm01x.corrupt_readback = true;
    assert(tm01x_write_cyfral(host, 0x12345678) == false);
    assert(g_tm01x.finalized == false);
    assert(g_tm01x.finalize_cmd == 0);

    mock_tm01x_reset_state();
    g_tm01x.corrupt_readback = true;
    assert(tm01x_write_metakom(host, 0xAAAAAAAA) == false);
    assert(g_tm01x.finalized == false);
    assert(g_tm01x.finalize_cmd == 0);

    onewire_host_free(host);
}

static void test_tm01x_write_no_presence_returns_false(void) {
    OneWireHost* host = onewire_host_alloc(&gpio_ibutton);
    const uint8_t dallas_rom[8] = {0x01, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77};

    mock_tm01x_reset_state();
    g_tm01x.present = false;
    assert(tm01x_write_cyfral(host, 0x12345678) == false);
    assert(g_tm01x.written_bit_count == 0);

    mock_tm01x_reset_state();
    g_tm01x.present = false;
    assert(tm01x_write_metakom(host, 0xAAAAAAAA) == false);
    assert(g_tm01x.written_bit_count == 0);

    mock_tm01x_reset_state();
    g_tm01x.present = false;
    assert(tm01x_write_dallas(host, dallas_rom, sizeof(dallas_rom)) == false);
    assert(g_tm01x.written_bit_count == 0);

    onewire_host_free(host);
}

static void test_tm01x_write_dallas_unchanged(void) {
    OneWireHost* host = onewire_host_alloc(&gpio_ibutton);
    const uint8_t dallas_rom[8] = {0x01, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77};

    mock_tm01x_reset_state();
    assert(tm01x_write_dallas(host, dallas_rom, sizeof(dallas_rom)) == true);
    assert(g_tm01x.written_bit_count == 64);
    assert(g_tm01x.finalized == false);
    assert(memcmp(g_tm01x.stored_rom, dallas_rom, 8) == 0);

    mock_tm01x_reset_state();
    g_tm01x.corrupt_readback = true;
    assert(tm01x_write_dallas(host, dallas_rom, sizeof(dallas_rom)) == false);

    onewire_host_free(host);
}

static void test_misc_group_features_and_write_targets(void) {
    iButtonProtocolGroupData* group = ibutton_protocol_group_misc.alloc();

    assert(
        ibutton_protocol_group_misc.get_features(group, iButtonProtocolMiscCyfral) ==
        iButtonProtocolFeatureWriteId);
    assert(
        ibutton_protocol_group_misc.get_features(group, iButtonProtocolMiscMetakom) ==
        iButtonProtocolFeatureWriteId);

    assert(
        ibutton_protocol_group_misc.get_write_targets(group, iButtonProtocolMiscCyfral) ==
        IBUTTON_WRITE_TARGET_BIT(iButtonWriteTargetTM01x));
    assert(
        ibutton_protocol_group_misc.get_write_targets(group, iButtonProtocolMiscMetakom) ==
        IBUTTON_WRITE_TARGET_BIT(iButtonWriteTargetTM01x));

    ibutton_protocol_group_misc.free(group);
}

static void test_misc_group_write_cyfral_end_to_end(void) {
    mock_tm01x_reset_state();
    mock_comp_reset();

    iButtonProtocolGroupData* group = ibutton_protocol_group_misc.alloc();
    uint16_t key_data = 0x1234;

    g_comp.mode = MockCompModeCyfral;
    g_comp.cyfral_data = key_data;

    TargetCbRecorder rec = {0};
    const iButtonWriteTargetContext write_ctx = {
        .mask = IBUTTON_WRITE_TARGET_MASK_ALL,
        .target_cb = record_target_cb,
        .context = &rec,
    };

    assert(
        ibutton_protocol_group_misc.write_id(
            group, &key_data, iButtonProtocolMiscCyfral, &write_ctx) == true);

    assert(rec.calls == 1);
    assert(rec.last_target == iButtonWriteTargetTM01x);
    assert(rec.called_in_critical == false);
    assert(g_critical_depth == 0);
    assert(g_tm01x.finalized == true);
    assert(g_tm01x.finalize_cmd == 0xCA);
    assert(g_tm01x.read_rom_after_finalize == false);
    assert(g_tm01x.stop_before_comp_start == true);
    assert(g_tm01x.pins_reset_before_comp_start == true);
    assert(g_comp.comp_start_count == 1);
    assert(g_comp.comp_stop_count == 1);

    ibutton_protocol_group_misc.free(group);
}

static void test_misc_group_write_metakom_end_to_end(void) {
    mock_tm01x_reset_state();
    mock_comp_reset();

    iButtonProtocolGroupData* group = ibutton_protocol_group_misc.alloc();
    /* Even parity in every byte: 0xAA (4 ones), 0x55 (4 ones), 0x33 (4 ones), 0xCC (4 ones) */
    uint32_t key_data = 0xAA5533CC;

    g_comp.mode = MockCompModeMetakom;
    g_comp.metakom_data = key_data;

    TargetCbRecorder rec = {0};
    const iButtonWriteTargetContext write_ctx = {
        .mask = IBUTTON_WRITE_TARGET_MASK_ALL,
        .target_cb = record_target_cb,
        .context = &rec,
    };

    assert(
        ibutton_protocol_group_misc.write_id(
            group, &key_data, iButtonProtocolMiscMetakom, &write_ctx) == true);

    assert(rec.calls == 1);
    assert(rec.last_target == iButtonWriteTargetTM01x);
    assert(rec.called_in_critical == false);
    assert(g_critical_depth == 0);
    assert(g_tm01x.finalized == true);
    assert(g_tm01x.finalize_cmd == 0xCB);
    assert(g_tm01x.read_rom_after_finalize == false);
    assert(g_tm01x.stop_before_comp_start == true);
    assert(g_tm01x.pins_reset_before_comp_start == true);
    assert(g_comp.comp_start_count == 1);
    assert(g_comp.comp_stop_count == 1);

    ibutton_protocol_group_misc.free(group);
}

static void test_misc_group_write_comparator_mismatch_fails(void) {
    iButtonProtocolGroupData* group = ibutton_protocol_group_misc.alloc();
    const iButtonWriteTargetContext write_ctx = {
        .mask = IBUTTON_WRITE_TARGET_MASK_ALL,
        .target_cb = NULL,
        .context = NULL,
    };

    /* Case 1: wrong payload read back */
    mock_tm01x_reset_state();
    mock_comp_reset();
    uint16_t key_data = 0x1234;
    g_comp.mode = MockCompModeCyfral;
    g_comp.cyfral_data = 0x5678;
    assert(
        ibutton_protocol_group_misc.write_id(
            group, &key_data, iButtonProtocolMiscCyfral, &write_ctx) == false);

    /* Case 2: wrong protocol read back (Metakom instead of Cyfral) */
    mock_tm01x_reset_state();
    mock_comp_reset();
    g_comp.mode = MockCompModeMetakom;
    g_comp.metakom_data = 0xAAAAAAAA;
    assert(
        ibutton_protocol_group_misc.write_id(
            group, &key_data, iButtonProtocolMiscCyfral, &write_ctx) == false);

    /* Case 3: comparator readback times out with no signal */
    mock_tm01x_reset_state();
    mock_comp_reset();
    g_comp.mode = MockCompModeNone;
    assert(
        ibutton_protocol_group_misc.write_id(
            group, &key_data, iButtonProtocolMiscCyfral, &write_ctx) == false);

    ibutton_protocol_group_misc.free(group);
}

static void test_misc_group_metakom_odd_parity_rejected(void) {
    mock_tm01x_reset_state();
    mock_comp_reset();

    iButtonProtocolGroupData* group = ibutton_protocol_group_misc.alloc();
    uint32_t valid_key = 0xAAAAAAAA;
    uint32_t odd_key = 0xAAAAAAAB;

    assert(ibutton_protocol_group_misc.is_valid(group, &valid_key, iButtonProtocolMiscMetakom));
    assert(!ibutton_protocol_group_misc.is_valid(group, &odd_key, iButtonProtocolMiscMetakom));

    FuriString* err = furi_string_alloc();
    ibutton_protocol_group_misc.render_error(group, &odd_key, iButtonProtocolMiscMetakom, err);
    assert(furi_string_search_str(err, "parity", 0) != FURI_STRING_FAILURE);
    furi_string_free(err);

    TargetCbRecorder rec = {0};
    const iButtonWriteTargetContext write_ctx = {
        .mask = IBUTTON_WRITE_TARGET_MASK_ALL,
        .target_cb = record_target_cb,
        .context = &rec,
    };

    assert(
        ibutton_protocol_group_misc.write_id(
            group, &odd_key, iButtonProtocolMiscMetakom, &write_ctx) == false);
    assert(rec.calls == 0);
    assert(g_tm01x.start_count == 0);

    ibutton_protocol_group_misc.free(group);
}

typedef struct {
    int calls;
    iButtonWorkerWriteResult last_result;
} WorkerWriteRecorder;

static void record_worker_write_cb(void* ctx, iButtonWorkerWriteResult result) {
    WorkerWriteRecorder* rec = ctx;
    rec->calls++;
    rec->last_result = result;
}

static void test_disabled_tm01x_reports_no_enabled_target(void) {
    mock_tm01x_reset_state();
    mock_comp_reset();

    iButtonProtocols protocols = {
        .misc_group = ibutton_protocol_group_misc.alloc(),
    };
    iButtonKey* key = ibutton_key_alloc(4);

    const iButtonWriteTargetMask without_tm01x =
        IBUTTON_WRITE_TARGET_MASK_ALL & ~IBUTTON_WRITE_TARGET_BIT(iButtonWriteTargetTM01x);

    /* Direct write_id check: must not touch bus or call target_cb */
    TargetCbRecorder target_rec = {0};
    const iButtonWriteTargetContext write_ctx = {
        .mask = without_tm01x,
        .target_cb = record_target_cb,
        .context = &target_rec,
    };
    uint16_t cyfral_data = 0x1234;
    assert(
        ibutton_protocol_group_misc.write_id(
            protocols.misc_group, &cyfral_data, iButtonProtocolMiscCyfral, &write_ctx) == false);
    assert(target_rec.calls == 0);
    assert(g_tm01x.start_count == 0);

    /* Worker tick check for both Cyfral and Metakom */
    const iButtonProtocolLocalId misc_ids[2] = {
        iButtonProtocolMiscCyfral,
        iButtonProtocolMiscMetakom,
    };
    for(size_t i = 0; i < 2; i++) {
        WorkerWriteRecorder wrec = {0};
        iButtonWorker worker = {
            .protocols = &protocols,
            .key = key,
            .mode_index = iButtonWorkerModeWriteId,
            .write_cb = record_worker_write_cb,
            .cb_ctx = &wrec,
            .write_target_mask = without_tm01x,
            .write_target = iButtonWriteTargetMax,
            .write_targets_opted_in = true,
        };
        ibutton_key_set_protocol_id(key, misc_ids[i]);
        g_switched_mode = iButtonWorkerModeWriteId;

        ibutton_worker_modes[iButtonWorkerModeWriteId].tick(&worker);

        assert(wrec.calls == 1);
        assert(wrec.last_result == iButtonWorkerWriteNoEnabledTarget);
        assert(g_switched_mode == iButtonWorkerModeIdle);
        assert(g_tm01x.start_count == 0);
    }

    ibutton_key_free(key);
    ibutton_protocol_group_misc.free(protocols.misc_group);
}

typedef struct {
    iButtonWorkerEraseResult events[16];
    size_t count;
    bool called_in_critical;
} WorkerEraseRecorder;

static void record_worker_erase_cb(void* ctx, iButtonWorkerEraseResult result) {
    WorkerEraseRecorder* rec = ctx;
    assert(rec->count < 16);
    rec->events[rec->count++] = result;
    if(g_critical_depth != 0) rec->called_in_critical = true;
}

static void test_tm01x_unlock_cyfral_and_metakom(void) {
    OneWireHost* host = onewire_host_alloc(&gpio_ibutton);

    /* Cyfral finalize -> check_dallas false -> wrong mode fails -> Cyfral unlock succeeds -> writable */
    mock_tm01x_reset_state();
    assert(tm01x_write_cyfral(host, 0xDEADBEEF) == true);
    assert(g_tm01x.finalized == true);
    assert(tm01x_check_dallas(host) == false);

    assert(tm01x_unlock(host, Tm01xModeMetakom) == false);
    assert(g_tm01x.finalized == true);

    g_tm01x.unlock_verify_delay_resets = 2; /* Exercises retryable presence verification */
    assert(tm01x_unlock(host, Tm01xModeCyfral) == true);
    assert(g_tm01x.finalized == false);
    assert(g_tm01x.last_unlock_cmd == 0xCA);
    assert(tm01x_check_dallas(host) == true);

    const uint8_t dallas_rom[8] = {0x01, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0x11, 0x22};
    assert(tm01x_write_dallas(host, dallas_rom, sizeof(dallas_rom)) == true);

    /* Metakom finalize -> unlock with 0xCB succeeds */
    mock_tm01x_reset_state();
    assert(tm01x_write_metakom(host, 0xAA5533CC) == true);
    assert(g_tm01x.finalized == true);
    assert(tm01x_unlock(host, Tm01xModeMetakom) == true);
    assert(g_tm01x.finalized == false);
    assert(g_tm01x.last_unlock_cmd == 0xCB);
    assert(tm01x_check_dallas(host) == true);

    /* All-0x00 and all-0xFF ROMs are rejected by tm01x_check_dallas */
    mock_tm01x_reset_state();
    memset(g_tm01x.stored_rom, 0x00, sizeof(g_tm01x.stored_rom));
    assert(tm01x_check_dallas(host) == false);
    memset(g_tm01x.stored_rom, 0xFF, sizeof(g_tm01x.stored_rom));
    assert(tm01x_check_dallas(host) == false);

    onewire_host_free(host);
}

static void test_worker_erase_cyfral_and_metakom(void) {
    iButtonProtocols protocols = {
        .misc_group = ibutton_protocol_group_misc.alloc(),
    };

    /* Case 1: Finalized Cyfral TM01x blank */
    mock_tm01x_reset_state();
    mock_comp_reset();
    g_tm01x.finalized = true;
    g_tm01x.finalize_cmd = 0xCA;
    g_tm01x.stored_rom[0] = 0x55;
    g_comp.mode = MockCompModeCyfral;
    g_comp.cyfral_data = 0x1234;

    WorkerEraseRecorder rec = {0};
    iButtonWorker worker = {
        .protocols = &protocols,
        .mode_index = iButtonWorkerModeErase,
        .erase_cb = record_worker_erase_cb,
        .cb_ctx = &rec,
    };

    g_switched_mode = iButtonWorkerModeErase;
    ibutton_worker_modes[iButtonWorkerModeErase].start(&worker);
    assert(g_otg_enabled == true);
    assert(g_otg_enable_count == 1);

    ibutton_worker_modes[iButtonWorkerModeErase].tick(&worker);
    assert(rec.called_in_critical == false);
    assert(g_critical_depth == 0);
    assert(rec.count == 3);
    assert(rec.events[0] == iButtonWorkerEraseDetecting);
    assert(rec.events[1] == iButtonWorkerEraseErasing);
    assert(rec.events[2] == iButtonWorkerEraseSuccess);
    assert(g_switched_mode == iButtonWorkerModeIdle);
    assert(g_tm01x.finalized == false);
    assert(g_tm01x.last_unlock_cmd == 0xCA);

    ibutton_worker_modes[iButtonWorkerModeErase].stop(&worker);
    assert(g_otg_enabled == false);
    assert(g_otg_disable_count == 1);
    assert(worker.erase_host == NULL);
    assert(worker.erase_key == NULL);

    /* Case 2: Finalized Metakom TM01x blank */
    mock_tm01x_reset_state();
    mock_comp_reset();
    g_tm01x.finalized = true;
    g_tm01x.finalize_cmd = 0xCB;
    g_tm01x.stored_rom[0] = 0xAA;
    g_comp.mode = MockCompModeMetakom;
    g_comp.metakom_data = 0xAA5533CC;

    memset(&rec, 0, sizeof(rec));
    g_switched_mode = iButtonWorkerModeErase;
    ibutton_worker_modes[iButtonWorkerModeErase].start(&worker);
    ibutton_worker_modes[iButtonWorkerModeErase].tick(&worker);

    assert(rec.count == 3);
    assert(rec.events[0] == iButtonWorkerEraseDetecting);
    assert(rec.events[1] == iButtonWorkerEraseErasing);
    assert(rec.events[2] == iButtonWorkerEraseSuccess);
    assert(g_switched_mode == iButtonWorkerModeIdle);
    assert(g_tm01x.finalized == false);
    assert(g_tm01x.last_unlock_cmd == 0xCB);

    ibutton_worker_modes[iButtonWorkerModeErase].stop(&worker);
    assert(g_otg_enabled == false);

    ibutton_protocol_group_misc.free(protocols.misc_group);
}

static void test_worker_erase_already_writable_and_failure(void) {
    iButtonProtocols protocols = {
        .misc_group = ibutton_protocol_group_misc.alloc(),
    };

    /* Case 1: Already writable Dallas blank - must not send unlock */
    mock_tm01x_reset_state();
    mock_comp_reset();
    g_tm01x.finalized = false;
    g_tm01x.stored_rom[0] = 0x01;
    g_tm01x.stored_rom[1] = 0x42;

    WorkerEraseRecorder rec = {0};
    iButtonWorker worker = {
        .protocols = &protocols,
        .mode_index = iButtonWorkerModeErase,
        .erase_cb = record_worker_erase_cb,
        .cb_ctx = &rec,
    };

    ibutton_worker_modes[iButtonWorkerModeErase].start(&worker);
    ibutton_worker_modes[iButtonWorkerModeErase].tick(&worker);
    /* Second tick while still held must not spam duplicate AlreadyWritable events */
    ibutton_worker_modes[iButtonWorkerModeErase].tick(&worker);
    assert(rec.count == 1);
    assert(rec.events[0] == iButtonWorkerEraseAlreadyWritable);
    assert(g_tm01x.unlock_attempts_seen == 0);

    /* Removing the key returns to Waiting */
    g_tm01x.present = false;
    ibutton_worker_modes[iButtonWorkerModeErase].tick(&worker);
    assert(rec.count == 2);
    assert(rec.events[1] == iButtonWorkerEraseWaiting);

    /* Case 2: Non-TM01x Cyfral key fails unlock and stays Failure until lifted */
    mock_tm01x_reset_state();
    mock_comp_reset();
    g_tm01x.finalized = true;
    g_tm01x.finalize_cmd = 0xCA;
    g_tm01x.refuse_unlock = true;
    g_comp.mode = MockCompModeCyfral;
    g_comp.cyfral_data = 0x1234;

    memset(&rec, 0, sizeof(rec));
    ibutton_worker_modes[iButtonWorkerModeErase].tick(&worker);
    assert(rec.count == 3);
    assert(rec.events[0] == iButtonWorkerEraseDetecting);
    assert(rec.events[1] == iButtonWorkerEraseErasing);
    assert(rec.events[2] == iButtonWorkerEraseFailure);
    assert(g_tm01x.unlock_attempts_seen == 3);

    /* Still held: no repeated unlock attempts or UI flicker */
    ibutton_worker_modes[iButtonWorkerModeErase].tick(&worker);
    assert(rec.count == 3);
    assert(g_tm01x.unlock_attempts_seen == 3);

    /* Lifted: returns to Waiting */
    g_comp.mode = MockCompModeNone;
    ibutton_worker_modes[iButtonWorkerModeErase].tick(&worker);
    assert(rec.count == 4);
    assert(rec.events[3] == iButtonWorkerEraseWaiting);

    ibutton_worker_modes[iButtonWorkerModeErase].stop(&worker);
    assert(g_otg_enabled == false);

    ibutton_protocol_group_misc.free(protocols.misc_group);
}

int main(void) {
    test_tm01x_write_cyfral_protocol();
    test_tm01x_write_metakom_protocol();
    test_tm01x_write_prefinalize_verify_failure_does_not_finalize();
    test_tm01x_write_no_presence_returns_false();
    test_tm01x_write_dallas_unchanged();
    test_tm01x_unlock_cyfral_and_metakom();
    test_misc_group_features_and_write_targets();
    test_misc_group_write_cyfral_end_to_end();
    test_misc_group_write_metakom_end_to_end();
    test_misc_group_write_comparator_mismatch_fails();
    test_misc_group_metakom_odd_parity_rejected();
    test_disabled_tm01x_reports_no_enabled_target();
    test_worker_erase_cyfral_and_metakom();
    test_worker_erase_already_writable_and_failure();
    printf("ibutton_tm01x: all tests passed\n");
    return 0;
}
