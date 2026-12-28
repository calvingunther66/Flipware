/**
 * Module for interactive with Flipper Video Game Module (VGM)
 * @version Available with JS feature `vgm`
 * @module
 */

/**
 * @brief Get current VGM pitch, or undefined if VGM not present
 */
export declare function getPitch(): number | undefined;

/**
 * @brief Get current VGM roll, or undefined if VGM not present
 */
export declare function getRoll(): number | undefined;

/**
 * @brief Get current VGM yaw, or undefined if VGM not present
 */
export declare function getYaw(): number | undefined;

/**
 * @brief Wait until yaw changed by specified amount
 * 
 * Returns how much the yaw changed from initial value if it exceeded the
 * specified yaw angle, or returns 0 if it was not exceeded within the timeout
 * Or returns undefined if VGM is not present
 * 
 * @param angle How much the yaw needs to change
 * @param timeout Maximum time in milliseconds to wait for specified yaw change, default 3000ms
 */
export declare function deltaYaw(angle: number, timeout?: number): number | undefined;

/**
 * @brief Whether a Video Game Module is attached and its expansion link is up
 *
 * This is what the `gpio*` functions below need. It doesn't depend on the IMU,
 * unlike `getPitch()` and friends.
 * @version Flipware only
 */
export declare function present(): boolean;

/**
 * VGM breakout pin, as an RP2040 GPIO number: 16, 17 or 21 to 29.
 * Any other pin is refused by the module and throws.
 * GPIO 21, 24 and 25 also drive the VGM's RGB LED, so the module may
 * overwrite them when its link state changes.
 */
export type VgmPin = number;

/**
 * - `"in"`: input, no pull
 * - `"out"`: push-pull output, starts low
 * - `"up"`: input with pull-up
 * - `"down"`: input with pull-down
 */
export type VgmGpioMode = "in" | "out" | "up" | "down";

/**
 * @brief Set a VGM breakout pin's direction and pull
 *
 * Throws if the VGM doesn't answer or refuses the pin.
 * @version Flipware only
 */
export declare function gpioMode(pin: VgmPin, mode: VgmGpioMode): void;

/**
 * @brief Drive a VGM breakout pin that is in `"out"` mode
 *
 * Throws if the VGM doesn't answer, refuses the pin, or the pin isn't an output.
 * @version Flipware only
 */
export declare function gpioWrite(pin: VgmPin, level: boolean): void;

/**
 * @brief Read the level of a VGM breakout pin
 *
 * Throws if the VGM doesn't answer or refuses the pin.
 * @version Flipware only
 */
export declare function gpioRead(pin: VgmPin): boolean;

/**
 * @brief Read a VGM ADC pin (26 to 29), in millivolts (0 to 3300)
 *
 * Puts the pin in analog mode; call `gpioMode()` to use it as digital again.
 * Throws if the VGM doesn't answer or the pin has no ADC.
 * @version Flipware only
 */
export declare function gpioAdc(pin: VgmPin): number;

/**
 * @brief Read several VGM breakout pins at once
 *
 * One request to the module for all of them, so this is faster than several
 * `gpioRead()` calls, and the pins are read within a few microseconds.
 * @param pins 1 to 11 pins
 * @returns Their levels, in the same order
 * @version Flipware only
 */
export declare function gpioReadMany(pins: VgmPin[]): boolean[];

/**
 * @brief Drive several VGM breakout pins that are in `"out"` mode at once
 * @param pins 1 to 11 pins
 * @param levels The level for each
 * @version Flipware only
 */
export declare function gpioWriteMany(pins: VgmPin[], levels: boolean[]): void;

/**
 * @brief Watch a VGM breakout pin for level changes, see `gpioNextEdge()`
 *
 * The module notices the changes itself, with the time, so none is missed
 * while the script does something else. Needs VGM firmware 1.0.0 or newer.
 * @param pin The pin, in an input mode
 * @param edge Which changes, both if omitted; `"none"` stops watching
 * @version Flipware only
 */
export declare function gpioWatch(pin: VgmPin, edge?: "rise" | "fall" | "both" | "none"): void;

/** A level change on a pin */
export interface VgmEdge {
    pin: VgmPin;
    /** The new level */
    level: boolean;
    /** The module's clock in microseconds. Starts again from 0 after 71 minutes. */
    time: number;
}

/**
 * @brief Wait for the next level change on the pins that `gpioWatch()` watches
 *
 * Up to 64 changes are kept until this gets them.
 * @param timeout In milliseconds, forever if omitted. 0 doesn't wait.
 * @returns The change, or undefined if there was none in time
 * @version Flipware only
 */
export declare function gpioNextEdge(timeout?: number): VgmEdge | undefined;

/**
 * @brief Put a PWM signal on a VGM breakout pin, or change it
 *
 * Works on all pins but 24 and 25. The pins 16 and 17 share their frequency,
 * and so do 22 and 23, 26 and 27, 28 and 29. The signal stops when the script
 * ends.
 * @param pin The pin
 * @param frequency In Hz
 * @param duty In percent, 0 to 100
 * @returns The frequency that it got, which can be a little off
 * @version Flipware only
 */
export declare function pwm(pin: VgmPin, frequency: number, duty: number): number;

/**
 * @brief Make a VGM breakout pin an input again
 *
 * Stops its PWM signal, or closes the bus that it belongs to. This happens by
 * itself when the script ends.
 * @version Flipware only
 */
export declare function release(pin: VgmPin): void;

/**
 * I2C on the VGM breakout, from `i2c()`. The functions are those of the `i2c`
 * module, but addresses are the usual 7-bit ones.
 */
export interface VgmI2c {
    /** The clock in Hz that it got */
    speed: number;

    /**
     * @brief Find the devices
     * @returns The addresses that answer
     */
    scan(): number[];

    /**
     * @brief Whether a device answers
     * @param address 7-bit address
     * @param timeout In milliseconds, 100 if omitted
     */
    isDeviceReady(address: number, timeout?: number): boolean;

    /**
     * @brief Write to a device
     * @returns Whether it took all of it
     */
    write(address: number, data: number[] | ArrayBuffer, timeout?: number): boolean;

    /**
     * @brief Read from a device
     * @returns The bytes, or undefined if it doesn't answer
     */
    read(address: number, length: number, timeout?: number): ArrayBuffer | undefined;

    /**
     * @brief Write to a device (a register's number, usually), then read from
     * it without a stop in between
     * @returns The bytes, or undefined if it doesn't answer
     */
    writeRead(address: number, writeData: number[] | ArrayBuffer, readLength: number, timeout?: number): ArrayBuffer | undefined;
}

/**
 * @brief Open an I2C bus on the VGM breakout
 *
 * SDA and SCL must be 16 and 17, 22 and 23, 24 and 25, 26 and 27, or 28 and 29.
 * Two buses can be open at once, one of them on 22/23 or 26/27 and one on the
 * other pairs. The module's pull-ups are weak: long wires or high speeds need
 * resistors of a few kiloohms to 3.3 V.
 *
 * ```js
 * let vgm = require("vgm");
 * let i2c = vgm.i2c(16, 17);
 * // The temperature registers of a BME280
 * let raw = i2c.writeRead(0x76, [0xFA], 3);
 * ```
 * @param speed In Hz, 100000 if omitted
 * @version Flipware only
 */
export declare function i2c(sda: VgmPin, scl: VgmPin, speed?: number): VgmI2c;

/** SPI on the VGM breakout, from `spi()`. CS is low during each call. */
export interface VgmSpi {
    /** The clock in Hz that it got */
    speed: number;
    /** @brief Write bytes */
    write(data: number[] | ArrayBuffer): void;
    /** @brief Read bytes, with MOSI low */
    read(length: number): ArrayBuffer;
    /** @brief Write bytes and return those that came in at the same time */
    writeRead(data: number[] | ArrayBuffer): ArrayBuffer;
    /** @brief Write bytes (a command, usually), then read the answer */
    writeThenRead(data: number[] | ArrayBuffer, readLength: number): ArrayBuffer;
}

/**
 * Pins and settings for `spi()`
 */
export interface VgmSpiOptions {
    sck: VgmPin;
    mosi?: VgmPin;
    miso?: VgmPin;
    cs?: VgmPin;
    /** SPI mode, 0 to 3. 0 if omitted. */
    mode?: number;
    /** In Hz, 1000000 if omitted */
    speed?: number;
}

/**
 * @brief Open an SPI bus on any pins of the VGM breakout. There is one.
 * @version Flipware only
 */
export declare function spi(options: VgmSpiOptions): VgmSpi;

/** A UART on the VGM breakout, from `uart()` */
export interface VgmUart {
    /** The baud rate that it got */
    speed: number;
    /** @brief Send text or bytes */
    write(data: string | number[] | ArrayBuffer): void;
    /**
     * @brief Get what has come in, up to 128 characters
     * @param timeout How long to wait if there is nothing, in milliseconds,
     * forever if omitted
     */
    readAny(timeout?: number): string | undefined;
    /**
     * @brief Read a number of bytes. Less if they don't come in time.
     * @param timeout In milliseconds, forever if omitted
     */
    readBytes(length: number, timeout?: number): ArrayBuffer | undefined;
}

/**
 * @brief Open a UART on any two pins of the VGM breakout. There is one.
 *
 * 8 data bits, no parity, 1 stop bit. Up to 2048 received bytes are kept until
 * the script reads them. Needs VGM firmware 1.0.0 or newer.
 * @version Flipware only
 */
export declare function uart(tx: VgmPin, rx: VgmPin, baud: number): VgmUart;
