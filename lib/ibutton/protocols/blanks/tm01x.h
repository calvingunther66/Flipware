#pragma once

#include <core/kernel.h>
#include <one_wire/one_wire_host.h>

/*
 * A TM01x blank accepts a Dallas ID, a Cyfral code and a Metakom code.
 *
 * A Dallas ID is written as raw ROM bytes and is never finalized: no finalize
 * command is known for it.
 *
 * Cyfral and Metakom are written as a 36-bit frame with a 4-bit prefix and are
 * finalized into the matching mode. The frame is read back and compared before
 * the blank is finalized, so a blank that fails verification stays writable.
 * A finalized blank no longer answers 0x33 until it is unlocked back into
 * Dallas 1-Wire mode using the 0xD2 0x74 unlock prefix followed by the
 * mode-specific 0xCA (Cyfral) or 0xCB (Metakom) command.
 */

typedef enum {
    Tm01xModeCyfral,
    Tm01xModeMetakom,
} Tm01xMode;

/**
 * Write a Dallas (DS1990) ROM code into a TM01x blank.
 *
 * @param host       OneWire host instance.
 * @param data       ROM data, exactly 8 bytes.
 * @param data_size  Must be 8.
 *
 * @returns true if the data was written and read back without differences.
 */
bool tm01x_write_dallas(OneWireHost* host, const uint8_t* data, size_t data_size);

/**
 * Write a Cyfral code into a TM01x blank and finalize it.
 *
 * @param host  OneWire host instance.
 * @param code  32 code bits of the frame, most significant bit first, in the
 *              order they go on the wire.
 *
 * @returns true if the code was written, read back without differences and the
 *          finalize command was sent.
 */
bool tm01x_write_cyfral(OneWireHost* host, uint32_t code);

/**
 * Write a Metakom code into a TM01x blank and finalize it.
 *
 * @param host  OneWire host instance.
 * @param code  32 code bits of the frame, most significant bit first, in the
 *              order they go on the wire.
 *
 * @returns true if the code was written, read back without differences and the
 *          finalize command was sent.
 */
bool tm01x_write_metakom(OneWireHost* host, uint32_t code);

/**
 * Check if a blank currently responds to Dallas 1-Wire READ_ROM (0x33).
 *
 * @param host  OneWire host instance.
 *
 * @returns true if a device answered reset and returned a non-trivial ROM.
 */
bool tm01x_check_dallas(OneWireHost* host);

/**
 * Unlock a finalized Cyfral or Metakom TM01x blank back into Dallas 1-Wire mode.
 *
 * Sends the 0xD2 0x74 unlock prefix followed by the mode-specific command
 * (0xCA for Cyfral, 0xCB for Metakom) using TM01x timings, then verifies
 * Dallas 1-Wire presence via READ_ROM (0x33).
 *
 * @param host  OneWire host instance.
 * @param mode  The finalized mode the blank is currently operating in.
 *
 * @returns true if the blank answered Dallas 1-Wire 0x33 after unlocking.
 */
bool tm01x_unlock(OneWireHost* host, Tm01xMode mode);
