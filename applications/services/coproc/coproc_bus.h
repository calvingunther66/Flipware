/**
 * @file coproc_bus.h
 * @brief PWM, I2C, SPI and a UART on the Video Game Module's breakout pins.
 *
 * Pins are RP2040 GPIO numbers: 16, 17 and 21 to 29, 3.3 V only. Any pin works
 * for SPI and the UART. I2C needs a pair that belongs together: SDA on an even
 * pin and SCL on the next one (16/17, 22/23, 24/25, 26/27 or 28/29). There are
 * two I2C buses, so two pairs can be open at once: 22/23 and 26/27 are on one,
 * the others on the other. PWM works on all pins but 24 and 25, whose counter
 * makes the HDMI clock; 16/17, 22/23, 26/27 and 28/29 share a frequency.
 *
 * What the UART receives comes as events of CoprocTaskBus, see
 * coproc_events_enable(): [u8 CoprocBusOpUartOpen][u8 1 if bytes were lost
 * before these][bytes].
 *
 * The functions here wait for the module's answer. They are inline, so that
 * they take up space only in the apps that use them.
 */
#pragma once

#include "coproc.h"

#include <furi.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief CoprocTaskBus operations.
 *
 * A job is one record or more of [u8 op][u16 size LE][payload], and its result
 * a record of [u8 CoprocBusStatus][u16 size LE][data] for each.
 *
 * Keep in sync with app/coproc_bus.h in the VGM firmware, which has the
 * payloads.
 */
typedef enum {
    CoprocBusOpRelease = 0x00,
    CoprocBusOpPwm = 0x10,
    CoprocBusOpI2cOpen = 0x20,
    CoprocBusOpI2cTransfer = 0x21,
    CoprocBusOpI2cScan = 0x22,
    CoprocBusOpSpiOpen = 0x30,
    CoprocBusOpSpiTransfer = 0x31,
    CoprocBusOpUartOpen = 0x40,
    CoprocBusOpUartWrite = 0x41,
} CoprocBusOp;

typedef enum {
    CoprocBusStatusOk = 0,
    CoprocBusStatusBadPin = 1,
    CoprocBusStatusBadOp = 2,
    CoprocBusStatusBadArg = 3,
    CoprocBusStatusPinBusy = 4,
    CoprocBusStatusNotOpen = 5,
    CoprocBusStatusNoAck = 6,
    CoprocBusStatusTimeout = 7,
    CoprocBusStatusNoRoom = 8,
    CoprocBusStatusPairFreq = 9,
    CoprocBusStatusNoModule = 0xFF, /**< No module, or its firmware doesn't have this. */
} CoprocBusStatus;

/** @brief For a pin that isn't used. */
#define COPROC_BUS_PIN_NONE (0xFFU)

/** @brief coproc_bus_spi_transfer() flags */
#define COPROC_BUS_SPI_HOLD_CS (1U << 0) /**< CS stays low for the next transfer. */
#define COPROC_BUS_SPI_DUPLEX  (1U << 1) /**< Also returns what came in during the write. */

/** @brief The most bytes that a transfer can write, or read. */
#define COPROC_BUS_MAX_TRANSFER (4000U)

static inline const char* coproc_bus_status_text(CoprocBusStatus status) {
    switch(status) {
    case CoprocBusStatusOk:
        return "ok";
    case CoprocBusStatusBadPin:
        return "this pin can't do that";
    case CoprocBusStatusBadOp:
        return "the VGM's firmware is too old for that";
    case CoprocBusStatusBadArg:
        return "bad argument";
    case CoprocBusStatusPinBusy:
        return "another bus uses the pin";
    case CoprocBusStatusNotOpen:
        return "the bus isn't open";
    case CoprocBusStatusNoAck:
        return "no answer from the I2C device";
    case CoprocBusStatusTimeout:
        return "the I2C bus hangs, check pull-ups and wires";
    case CoprocBusStatusNoRoom:
        return "the VGM has no room, close a bus or the logic analyzer";
    case CoprocBusStatusPairFreq:
        return "the pin next to it has another PWM frequency";
    default:
        return "no answer, Flipware VGM firmware needed";
    }
}

/**
 * @brief Run one operation.
 *
 * @param[in] params, params_size the fixed part of the payload
 * @param[in] data, data_size what follows it; NULL and 0 for none
 * @param[out] out buffer for the result; NULL if there is none
 * @param[in,out] out_size its size, and the result's. NULL if there is none.
 * @param[in] timeout_ms on top of what the link takes
 */
static inline CoprocBusStatus coproc_bus_run(
    Coproc* coproc,
    CoprocBusOp op,
    const uint8_t* params,
    size_t params_size,
    const uint8_t* data,
    size_t data_size,
    uint8_t* out,
    size_t* out_size,
    uint32_t timeout_ms) {
    const size_t capacity = out_size ? *out_size : 0;
    if(out_size) *out_size = 0;
    if(!coproc_supports(coproc, CoprocTaskBus)) return CoprocBusStatusNoModule;

    const size_t payload_size = params_size + data_size;
    if(payload_size > COPROC_BUS_MAX_TRANSFER + 16) return CoprocBusStatusBadArg;
    uint8_t* job = (uint8_t*)malloc(3 + payload_size);
    job[0] = op;
    job[1] = payload_size;
    job[2] = payload_size >> 8;
    memcpy(job + 3, params, params_size);
    if(data_size) memcpy(job + 3 + params_size, data, data_size);

    size_t result_size = 3 + capacity;
    uint8_t* result = (uint8_t*)malloc(result_size);
    CoprocBusStatus status = CoprocBusStatusNoModule;
    if(coproc_run(
           coproc,
           CoprocTaskBus,
           job,
           3 + payload_size,
           result,
           &result_size,
           500 + timeout_ms,
           NULL) &&
       result_size >= 3) {
        const size_t size = result[1] | (result[2] << 8);
        if(size <= capacity && result_size == 3 + size) {
            status = (CoprocBusStatus)result[0];
            if(size) memcpy(out, result + 3, size);
            if(out_size) *out_size = size;
        }
    }
    free(result);
    free(job);
    return status;
}

static inline uint8_t* coproc_bus_put32(uint8_t* at, uint32_t value) {
    memcpy(at, &value, sizeof(value));
    return at + sizeof(value);
}

/** Runs an operation whose result is a number: the actual frequency. */
static inline CoprocBusStatus coproc_bus_run_open(
    Coproc* coproc,
    CoprocBusOp op,
    const uint8_t* params,
    size_t params_size,
    uint32_t* actual) {
    uint32_t value = 0;
    size_t size = sizeof(value);
    const CoprocBusStatus status =
        coproc_bus_run(coproc, op, params, params_size, NULL, 0, (uint8_t*)&value, &size, 0);
    if(actual) *actual = value;
    return status;
}

/** @brief Make a pin an input again. Closes the bus that it belongs to. */
static inline CoprocBusStatus coproc_bus_release(Coproc* coproc, uint8_t pin) {
    return coproc_bus_run(coproc, CoprocBusOpRelease, &pin, 1, NULL, 0, NULL, NULL, 0);
}

/**
 * @brief Put PWM on a pin, or change it.
 *
 * @param[in] duty in 1/100 %: 0 to 10000
 * @param[out] actual the frequency that it got; may be NULL
 */
static inline CoprocBusStatus
    coproc_bus_pwm(Coproc* coproc, uint8_t pin, uint32_t hz, uint16_t duty, uint32_t* actual) {
    uint8_t params[7] = {pin};
    uint8_t* at = coproc_bus_put32(params + 1, hz);
    at[0] = duty;
    at[1] = duty >> 8;
    return coproc_bus_run_open(coproc, CoprocBusOpPwm, params, sizeof(params), actual);
}

/**
 * @brief Open an I2C bus. The module's weak pull-ups are on.
 *
 * @param[out] bus for the functions below
 * @param[out] actual the frequency that it got; may be NULL
 */
static inline CoprocBusStatus coproc_bus_i2c_open(
    Coproc* coproc,
    uint8_t sda,
    uint8_t scl,
    uint32_t hz,
    uint8_t* bus,
    uint32_t* actual) {
    uint8_t params[6] = {sda, scl};
    coproc_bus_put32(params + 2, hz);
    uint8_t result[5] = {0};
    size_t size = sizeof(result);
    const CoprocBusStatus status = coproc_bus_run(
        coproc, CoprocBusOpI2cOpen, params, sizeof(params), NULL, 0, result, &size, 0);
    *bus = result[0];
    if(actual) memcpy(actual, result + 1, sizeof(*actual));
    return status;
}

/**
 * @brief Write to an I2C device, then read from it with a repeated start.
 *
 * @param[in] address 7 bits, 0x08 to 0x77
 * @param[in] data, data_size to write; may be NULL and 0 if in_size isn't 0
 * @param[out] in buffer for in_size bytes, or NULL if that is 0
 * @param[in] timeout_ms for the write and the read each, up to 2550
 */
static inline CoprocBusStatus coproc_bus_i2c_transfer(
    Coproc* coproc,
    uint8_t bus,
    uint8_t address,
    const uint8_t* data,
    size_t data_size,
    uint8_t* in,
    size_t in_size,
    uint32_t timeout_ms) {
    if(in_size > COPROC_BUS_MAX_TRANSFER) return CoprocBusStatusBadArg;
    const uint32_t timeout = CLAMP((timeout_ms + 9) / 10, 255UL, 1UL);
    const uint8_t params[5] = {
        bus, address, (uint8_t)in_size, (uint8_t)(in_size >> 8), (uint8_t)timeout};
    size_t size = in_size;
    const CoprocBusStatus status = coproc_bus_run(
        coproc,
        CoprocBusOpI2cTransfer,
        params,
        sizeof(params),
        data,
        data_size,
        in,
        &size,
        timeout * 20);
    return status == CoprocBusStatusOk && size != in_size ? CoprocBusStatusNoModule : status;
}

/**
 * @brief Find the I2C devices.
 *
 * @param[out] found buffer for their addresses, 112 of them at most
 * @param[in,out] count its size, and how many there are
 */
static inline CoprocBusStatus
    coproc_bus_i2c_scan(Coproc* coproc, uint8_t bus, uint8_t* found, size_t* count) {
    return coproc_bus_run(coproc, CoprocBusOpI2cScan, &bus, 1, NULL, 0, found, count, 1000);
}

/** @brief Pins and settings of the SPI bus. */
typedef struct {
    uint8_t sck;
    uint8_t mosi; /**< Or COPROC_BUS_PIN_NONE. */
    uint8_t miso; /**< Or COPROC_BUS_PIN_NONE. */
    uint8_t cs; /**< Or COPROC_BUS_PIN_NONE. */
    uint8_t mode; /**< 0 to 3: CPOL * 2 + CPHA */
    uint32_t hz;
} CoprocBusSpi;

/** @brief Open the SPI bus. There is one. */
static inline CoprocBusStatus
    coproc_bus_spi_open(Coproc* coproc, const CoprocBusSpi* spi, uint32_t* actual) {
    uint8_t params[9] = {spi->sck, spi->mosi, spi->miso, spi->cs, spi->mode};
    coproc_bus_put32(params + 5, spi->hz);
    return coproc_bus_run_open(coproc, CoprocBusOpSpiOpen, params, sizeof(params), actual);
}

/**
 * @brief Write, then read, most significant bit first. MOSI is low during the
 * read.
 *
 * @param[in] flags COPROC_BUS_SPI_*
 * @param[out] in buffer for in_size bytes; with COPROC_BUS_SPI_DUPLEX for
 *             data_size + in_size
 */
static inline CoprocBusStatus coproc_bus_spi_transfer(
    Coproc* coproc,
    uint8_t flags,
    const uint8_t* data,
    size_t data_size,
    uint8_t* in,
    size_t in_size) {
    const uint8_t params[3] = {flags, (uint8_t)in_size, (uint8_t)(in_size >> 8)};
    const size_t expected = in_size + ((flags & COPROC_BUS_SPI_DUPLEX) ? data_size : 0);
    if(expected > COPROC_BUS_MAX_TRANSFER) return CoprocBusStatusBadArg;
    size_t size = expected;
    const CoprocBusStatus status = coproc_bus_run(
        coproc,
        CoprocBusOpSpiTransfer,
        params,
        sizeof(params),
        data,
        data_size,
        in,
        &size,
        // At the slowest rate of 1 kHz a byte takes 8 ms
        (data_size + in_size) * 8);
    return status == CoprocBusStatusOk && size != expected ? CoprocBusStatusNoModule : status;
}

/** @brief Open the UART, 8 data bits, no parity, 1 stop bit. There is one. */
static inline CoprocBusStatus
    coproc_bus_uart_open(Coproc* coproc, uint8_t tx, uint8_t rx, uint32_t baud, uint32_t* actual) {
    uint8_t params[6] = {tx, rx};
    coproc_bus_put32(params + 2, baud);
    return coproc_bus_run_open(coproc, CoprocBusOpUartOpen, params, sizeof(params), actual);
}

/** @brief Send bytes. At a low baud rate this takes as long as they do. */
static inline CoprocBusStatus
    coproc_bus_uart_write(Coproc* coproc, const uint8_t* data, size_t size) {
    CoprocBusStatus status = CoprocBusStatusOk;
    while(size && status == CoprocBusStatusOk) {
        uint8_t taken[2] = {0};
        size_t taken_size = sizeof(taken);
        const size_t piece = MIN(size, 1024U);
        status = coproc_bus_run(
            coproc, CoprocBusOpUartWrite, data, piece, NULL, 0, taken, &taken_size, 0);
        const size_t count = taken[0] | (taken[1] << 8);
        if(status == CoprocBusStatusOk && (!count || count > piece)) {
            status = CoprocBusStatusNoModule;
        }
        data += count;
        size -= MIN(count, size);
    }
    return status;
}

#ifdef __cplusplus
}
#endif
