# Expansion Module Protocol {#expansion_protocol}

## Terms and definitions

- Expansion Module: A third-party hardware unit meant for use with Flipper Zero by connecting it to its GPIO header.
- Expansion Module Protocol: A serial-based, byte-oriented, synchronous communication protocol described in this document.
- Host: Hardware unit tasked with serving requests. Used interchangeably with Flipper, Server, Host etc. throughout this document.
- Device: Used interchangeably with Expansion Module, Module, Client, etc.
- RPC: Remote Procedure Call, a protobuf-based communication protocol widely used by Flipper Zero companion applications.
- Timeout Interval: Period of inactivity to be treated as a loss of connection, also denoted as Tto. Equals to 250 ms.
- Baud Rate Switch Dead Time: Period of time after baud rate change during which no communication is allowed, also denoted Tdt. Equals to 25 ms.

## Features

- Automatic expansion module detection
- Baud rate negotiation
- Basic error detection
- Request-response communication flow
- Integration with Flipper RPC protocol

## Hardware

Depending on the UART selected for communication, the following pins area available for the expansion modules to connect to:

| UART   | Tx pin | Rx pin |
|--------|--------|--------|
| USART  | 13     | 14     |
| LPUART | 15     | 16     |

## Frame structure

Each frame consists of a header (1 byte), contents (size depends on frame type) and checksum (1 byte) fields:

| Header (1 byte) | Contents (0 or more bytes) | Checksum (1 byte) |
|-----------------|----------------------------|-------------------|
| Frame type      | Frame payload              | XOR checksum      |

### Heartbeat frame

HEARTBEAT frames are used to maintain an idle connection. In the event of not receiving any frames within Tto, either side must cease all communications and be ready to initiate the connection again.

| Header (1 byte) | Checksum (1 byte) |
|-----------------|-------------------|
| 0x01            | XOR checksum      |

Note that the contents field is not present (0 bytes length).

### Status frame

STATUS frames are used to report the status of a transaction. Every received frame MUST be confirmed by a matching STATUS response.

| Header (1 byte) | Contents (1 byte) | Checksum (1 byte) |
|-----------------|-------------------|-------------------|
| 0x02            | Error code        | XOR checksum      |

The `Error code` field SHALL have one of the following values:

| Error code | Meaning                 |
|------------|-------------------------|
| 0x00       | OK (No error)           |
| 0x01       | Unknown error           |
| 0x02       | Baud rate not supported |

### Baud rate frame

BAUD RATE frames are used to negotiate communication speed. The initial connection SHALL always happen at 9600 baud. The first message sent by the module MUST be a BAUD RATE frame, even if a different speed is not required.

| Header (1 byte) | Contents (4 bytes) | Checksum (1 byte) |
|-----------------|--------------------|-------------------|
| 0x03            | Baud rate          | XOR checksum      |

If the requested baud rate is supported by the host, it SHALL respond with a STATUS frame with an OK error code, otherwise the error code SHALL be 0x02 (Baud rate not supported). Until the negotiation succeeds, the speed SHALL remain at 9600 baud. The module MAY send additional BAUD RATE frames with alternative speeds in case the initial request was refused. No other frames are allowed until the speed negotiation succeeds.

### Control frame

CONTROL frames are used to control various aspects of the communication and enable/disable various device features.

| Header (1 byte) | Contents (1 byte) | Checksum (1 byte) |
|-----------------|-------------------|-------------------|
| 0x04            | Command           | XOR checksum      |

The `Command` field SHALL have one of the following values:

| Command | Meaning                  | Note |
|---------|--------------------------|:----:|
| 0x00    | Start RPC session        | 1    |
| 0x01    | Stop RPC session         | 2    |
| 0x02    | Enable OTG (5V) on GPIO  | 3    |
| 0x03    | Disable OTG (5V) on GPIO | 3    |

Notes:

1. Must only be used while the RPC session NOT active.
2. Must only be used while the RPC session IS active.
3. See 1, otherwise OTG is to be controlled via RPC messages.

### Data frame

DATA frames are used to transmit arbitrary data in either direction. Each DATA frame can hold up to 64 bytes. If an RPC session is currently open, all received bytes are forwarded to it.

| Header (1 byte) | Contents (1 to 65 byte(s)) | Checksum (1 byte) |
|-----------------|----------------------------|-------------------|
| 0x05            | Data                       | XOR checksum      |

The `Data` field SHALL have the following structure:

| Data size (1 byte) | Data (0 to 64 bytes) |
|--------------------|----------------------|
| 0x00 ... 0x40      | Arbitrary data       |

### Coprocessor frame

COPROCESSOR frames carry chunked compute-offload and hardware-expander job messages (requests and results) as well as capability negotiation between the Flipper and a Flipware-compatible expansion module (such as the Video Game Module). The coprocessor channel is independent of an active RPC session and may be freely interleaved with `DATA`, `STATUS`, and `HEARTBEAT` frames at any time after baud-rate negotiation completes.

Every COPROCESSOR frame MUST be confirmed with a `STATUS` frame, in the order in which the frames came: `0x00` (OK), or `0x01` (Unknown error) to refuse the message that the chunk belongs to, because it is out of sequence, too big, or (an event) not wanted. A refused message ends there, and its sender MUST NOT send more of it. The link stays up, and the next message starts afresh.

| Header (1 byte) | Contents (9 to 65 bytes) | Checksum (1 byte) |
|-----------------|--------------------------|-------------------|
| 0x06            | Coprocessor chunk        | XOR checksum      |

The `Coprocessor chunk` contents SHALL have the following packed little-endian structure:

| Offset | Field         | Type              | Description                                                               |
|--------|---------------|-------------------|---------------------------------------------------------------------------|
| 0..1   | `job_id`      | `uint16_t` (LE)   | Sender-assigned job ID (`1..65535`). `0` is reserved for module `HELLO`.  |
| 2      | `task_type`   | `uint8_t`         | Task identifier (see table below).                                        |
| 3      | `flags`       | `uint8_t`         | Bits 0..3: `ExpansionFrameCoprocFlag`. Bits 4..7: result window.          |
| 4..5   | `chunk_seq`   | `uint16_t` (LE)   | Zero-based index of this chunk within the message.                        |
| 6..7   | `chunk_total` | `uint16_t` (LE)   | Total number of chunks in this message (`>= 1`).                          |
| 8      | `payload_len` | `uint8_t`         | Payload byte length in this chunk (`0x00 ... 0x38`, max 56 bytes).        |
| 9..    | `payload`     | `uint8_t[0..56]`  | Chunk payload bytes (valid up to `payload_len`).                          |

#### Coprocessor flags

| Bit | Mask   | Name                              | Meaning                                                                  |
|-----|--------|-----------------------------------|--------------------------------------------------------------------------|
| 0   | `0x01` | `ExpansionFrameCoprocFlagRequest` | Set on a job (Flipper → module) and on an event (module → Flipper).      |
| 1   | `0x02` | `ExpansionFrameCoprocFlagFirst`   | Set on the first chunk (`chunk_seq == 0`) of a message.                  |
| 2   | `0x04` | `ExpansionFrameCoprocFlagLast`    | Set on the final chunk (`chunk_seq == chunk_total - 1`) of a message.    |
| 3   | `0x08` | `ExpansionFrameCoprocFlagError`   | Set on a result chunk to indicate the job failed; payload is undefined.  |
| 4-7 | `0xF0` | (window)                          | On a job: how many chunks of its result may be unconfirmed. `0`: one.    |

#### Coprocessor task types

| `task_type` | Constant                         | Description                                                         |
|-------------|----------------------------------|---------------------------------------------------------------------|
| `0x00`      | `CoprocTaskCrc32`                | IEEE 802.3 CRC-32 (pipeline smoke test; has local fallback).        |
| `0x01`      | `CoprocTaskCompressHeatshrink`   | Heatshrink LZSS compression (has local fallback).                   |
| `0x02`      | `CoprocTaskDecompressHeatshrink` | Heatshrink LZSS decompression (has local fallback).                 |
| `0x03`      | `CoprocTaskHidInject`            | Type and point through the module's USB port (no local fallback).   |
| `0x04`      | `CoprocTaskGpio`                 | Remote VGM breakout GPIO expander (3-byte records; no fallback).    |
| `0x05`      | `CoprocTaskEvents`               | Say which events are wanted (see below); its events: job progress.  |
| `0x06`      | `CoprocTaskMotion`               | Reserved: motion sensor events.                                     |
| `0x07`      | `CoprocTaskBus`                  | PWM, I2C, SPI and a UART on the breakout (no fallback, see below).  |
| `0x08`      | `CoprocTaskBench`                | Reserved: measuring on the breakout.                                |
| `0x09`      | `CoprocTaskDesktop`              | Reserved: the VGM desktop.                                          |
| `0xFF`      | `COPROC_TASK_HELLO`              | Module capability hello announcement (protocol v2).                 |

#### Which jobs are worth sending

The RP2040 is quicker than the Flipper's own processor, but every byte has to cross the link first. At 2,000,000 baud and 56 bytes of payload in a frame of 67, a byte takes 6 µs, which is about 380 cycles of the Flipper's 64 MHz processor. So a job can only be quicker on the module if the Flipper needs more than 380 cycles for each byte that goes there or comes back.

| Job                            | What the Flipper needs for a byte     | 4,000 bytes over the link alone | Worth sending? |
|--------------------------------|---------------------------------------|---------------------------------|----------------|
| CRC-32, SHA-256                | Tens of cycles                        | 24 ms                           | No             |
| Heatshrink decompression       | Tens of cycles, and the result is bigger than the input | 24 ms and more | No             |
| Heatshrink compression         | Hundreds of cycles: it searches a window for each byte | 24 ms, and the result comes back | Close, measure it |
| Parsing JSON or drawing for the Flipper's screen | Tens of cycles      | 24 ms                           | No             |
| Drawing for HDMI               | The module has to have the data anyway | none extra                     | Yes            |
| Pins, buses, typing over USB-C | The Flipper doesn't have these        | under 1 ms                      | Yes            |

`vgm speed` on the CLI measures the ones that both sides can do, on your Flipper with your module, and says which side wins. Flipware itself sends no CRC, hash or compression job to the module: only the commands `storage crc32` and `storage heatshrink` do, which are there to test the link. An app that wants to should have a win in `vgm speed` first.

#### Capability negotiation (protocol v2)

To stay 100% backward compatible with stock Video Game Module firmware `0.1.0` (which only understands frame types `0x01..0x05` and drops the link on unknown frame types), the Flipper never sends unsolicited `0x06` frames when a module connects.

Instead, a Flipware-compatible module announces its capabilities immediately after baud-rate negotiation by sending a single-chunk `ExpansionFrameTypeCoproc` result frame with `job_id = 0`, `task_type = 0xFF` (`COPROC_TASK_HELLO`), and `flags = First | Last` (`0x06`). Its payload is a little-endian `CoprocCapabilities` structure (12 bytes minimum, 16 bytes full):

| Offset | Field              | Type            | Description                                                            |
|--------|--------------------|-----------------|------------------------------------------------------------------------|
| 0      | `protocol_version` | `uint8_t`       | Coprocessor protocol version (`2` for capability hello).               |
| 1      | `fw_major`         | `uint8_t`       | Module firmware major version.                                         |
| 2      | `fw_minor`         | `uint8_t`       | Module firmware minor version.                                         |
| 3      | `fw_patch`         | `uint8_t`       | Module firmware patch version.                                         |
| 4..7   | `task_mask`        | `uint32_t` (LE) | Bitmask of supported `CoprocTaskType` values (bit `N` = task `N`).     |
| 8..9   | `max_payload`      | `uint16_t` (LE) | Maximum reassembled message size supported by the module (bytes).      |
| 10     | `window`           | `uint8_t`       | Unconfirmed chunks that the module takes, if `features` has bit 1.     |
| 11     | `features`         | `uint8_t`       | Bit 0: sends events. Bit 1: `window` counts.                           |
| 12..15 | `baud_rate`        | `uint32_t` (LE) | Optional; negotiated UART baud rate (e.g. `2000000`).                  |

When a stock VGM `0.1.0` connects (at `1,843,200` baud), it sends no `COPROC_TASK_HELLO` frame, so `coproc_supports()` returns `false` for all tasks, `coproc_run()` skips UART offload and uses local fallbacks (or fails fast), and HDMI screen mirroring over RPC continues uninterrupted. For backward compatibility with Flipware VGM protocol v1 firmware (and FlipperEmu), a module that negotiates `2,000,000` baud without sending `COPROC_TASK_HELLO` is treated as protocol v1 (supporting tasks `0..4`); if a v2 `COPROC_TASK_HELLO` arrives on the same connection, its explicit `task_mask` takes precedence. A version 1 module's firmware is out of date (`coproc_module_is_outdated()`): it gets one chunk at a time and has no events. Capabilities are automatically invalidated whenever the expansion module disconnects or reconnects.

#### Windows (protocol v2)

At 2 Mbaud a chunk takes 330 µs to send, and waiting for a `STATUS` after each one doubles that. With a window, up to that many chunks are sent before the first of them is confirmed. The Flipper uses the window of the module's hello for jobs, and tells the module in each job (bits 4..7 of `flags`) how much of the result it takes: 3 chunks, so that all that can be on its way at once fits the 256 bytes that the UART collects by itself. A side that knows of no window sends one chunk at a time.

A coprocessor chunk and a `DATA` frame of the same sender are never unconfirmed at the same time, so that it is clear what a `STATUS` belongs to.

#### Events (protocol v2)

A module whose hello has the events feature can send messages of its own accord. They are chunked as jobs are and have the Request flag, a `job_id` that the module counts itself, and the `task_type` that they are about. There is no result.

The module sends only what is asked for: a `CoprocTaskEvents` job has a 4-byte mask (bit `N`: events of task `N`), which replaces the one before, and its result is the part of it that the module can send. The Flipper refuses an event that nobody wants any more, and the module then stops sending that task's events until it is asked again. A module forgets the mask when the link goes down.

| `task_type` | Event payload                                                                                   |
|-------------|-------------------------------------------------------------------------------------------------|
| `0x03`      | Keys and mouse from the VGM desktop's viewer, in the records that `CoprocTaskHidInject` takes.   |
| `0x04`      | Pin edges, 6 bytes each: pin, level after it, time in µs (`uint32_t`). Pin `0xFF`: some were lost. |
| `0x05`      | Progress of a job: `job_id` (`uint16_t`), percent (`uint8_t`).                                  |
| `0x07`      | What the breakout's UART received: `0x40`, `1` if bytes were lost before these, bytes.          |

`vgm gpio 16 watch` on the CLI shows a pin's edges as they come, and `vgm info` what the module's hello said.

#### Keyboard and mouse

`CoprocTaskHidInject` types and points on the computer that the module's own USB-C port is plugged into. The Flipper's USB port and Bluetooth stay free, so the CLI or qFlipper can go on meanwhile. A job is records of `[type: uint8_t][size: uint16_t][payload]`:

| Type   | Payload                                                                  |
|--------|--------------------------------------------------------------------------|
| `0x01` | Press a key: HID keyboard usage (`uint16_t`)                             |
| `0x02` | Release a key: HID keyboard usage (`uint16_t`)                           |
| `0x04` | Move the mouse: x, y (`int8_t` each)                                     |
| `0x05` | Mouse button: 0 left, 1 right, 2 middle; 1 down or 0 up                  |
| `0x06` | Scroll (`int8_t`)                                                        |
| `0x07` | Press a media key: HID consumer usage (`uint16_t`)                       |
| `0x08` | Release everything                                                       |
| `0x09` | Release a media key: HID consumer usage (`uint16_t`)                     |
| `0x0A` | Nothing; asks whether a computer is there                                |
| `0x0B` | Asks for the keyboard's lights: bit 0 Num, 1 Caps, 2 Scroll Lock         |

The result is one byte, `0` if the computer has taken all of it, and with `0x0B` a second one with the lights. `applications/services/coproc/coproc_hid.h` has functions for all of this. On the Flipper, these use it:

- **Bad KB:** choose VGM as the connection, with Right on the script's screen or in its Config. An `ID` line in a script is left out then, because the module has a USB ID of its own.
- **[VGM] USB Remote** (Apps > GPIO > VGM): the USB and Bluetooth remotes' screens, through the module.

The module also has a motion sensor, which is wired to the Flipper directly and works with any module firmware. All three remotes have an Air Mouse that uses it: point the Flipper to move the pointer.

#### Bus expander

`CoprocTaskBus` puts PWM, I2C, SPI and a UART on the module's breakout pins (RP2040 GPIO 16, 17 and 21 to 29, 3.3 V only). A job is one record or more of `[op: uint8_t][size: uint16_t][payload]`, and its result has a record of `[status: uint8_t][size: uint16_t][data]` for each, in the same order. A record that is refused doesn't stop the ones after it. Numbers are little-endian.

| `op`   | Name         | Payload                                                                                    | Data                      |
|--------|--------------|--------------------------------------------------------------------------------------------|---------------------------|
| `0x00` | Release      | pin                                                                                        |                           |
| `0x10` | PWM          | pin, Hz (`uint32_t`), duty from 0 to 10000 (`uint16_t`)                                    | actual Hz (`uint32_t`)    |
| `0x20` | I2C open     | SDA, SCL, Hz (`uint32_t`)                                                                  | bus, actual Hz (`uint32_t`) |
| `0x21` | I2C transfer | bus, address, bytes to read (`uint16_t`), timeout in 10 ms (`uint8_t`), bytes to write     | bytes read                |
| `0x22` | I2C scan     | bus                                                                                        | addresses that answer     |
| `0x30` | SPI open     | SCK, MOSI, MISO, CS (`0xFF`: none), mode, Hz (`uint32_t`)                                  | actual Hz (`uint32_t`)    |
| `0x31` | SPI transfer | flags (bit 0: leave CS low, bit 1: return what comes in during the write), bytes to read (`uint16_t`), bytes to write | bytes read |
| `0x40` | UART open    | TX, RX, baud (`uint32_t`)                                                                  | actual baud (`uint32_t`)  |
| `0x41` | UART write   | bytes                                                                                      | bytes taken (`uint16_t`)  |

The statuses are `0` for good, and else `1` this pin can't do that, `2` unknown op, `3` bad argument, `4` another bus has the pin, `5` the bus isn't open, `6` no I2C device answered, `7` the I2C bus hangs, `8` no PIO or DMA left in the module, `9` the pin that shares the PWM frequency has another one.

- **I2C** needs SDA on an even pin and SCL on the next: 16/17, 24/25 or 28/29 for one bus, 22/23 or 26/27 for the other. The module's pull-ups are weak, so long wires need resistors.
- **SPI and the UART** work on any pins, and there is one of each.
- **PWM** works on all pins but 24 and 25. 16/17, 22/23, 26/27 and 28/29 share a frequency.
- Setting a pin's mode with `CoprocTaskGpio` closes the bus that it is on.

`applications/services/coproc/coproc_bus.h` has a function for each. Without writing an app, there are three ways to use the pins:

- **CLI:** `vgm i2c 16 17 scan`, `vgm i2c 16 17 read 0x76 0xD0 1`, `vgm spi`, `vgm pwm`, `vgm uart` and `vgm release`. `vgm` alone lists them all.
- **JavaScript:** `require("vgm")` has `i2c()`, `spi()`, `uart()`, `pwm()`, and `gpioWatch()` for edges.
- **GPIO app:** "Video Game Module" shows and sets the pins and scans for I2C devices. It also says whether the module's firmware is up to date.

## Communication flow

In order for the host to be able to detect the module, the respective feature must be enabled first. This can be done via the GUI by going to `Settings → Expansion Modules` and selecting the required `Listen UART` or programmatically by calling `expansion_enable()`. Likewise, disabling this feature via the same GUI or by calling `expansion_disable()` will result in ceasing all communications and not being able to detect any connected modules.

The communication is always initiated by the module by the means of shortly pulling the RX pin down. The host SHALL respond with a HEARTBEAT frame indicating that it is ready to receive requests. The module then MUST issue a BAUDRATE request within Tto. Failure to do so will result in the host dropping the connection and returning to its initial state.

```
        MODULE               |            FLIPPER
-----------------------------+---------------------------
                             |        (Start)
Pull down RX                -->
                            <--       Heartbeat
Baud Rate                   -->
                            <--       Status [OK | Error]
                             |
(Module changes baud rate    |        (Flipper changes 
 and waits for Tdt)          |         baud rate)
                             |
Control [Start RPC]         -->
                            <--       Status [OK | Error]
-----------------------------+--------------------------- (1)
Data [RPC Request]          -->
                            <--       Status [OK | Error]
                            <--       Data [RPC Response]
Status [OK | Error]         -->
-----------------------------+--------------------------- (2)
Data [RPC Request pt.1]     -->
                            <--       Status [OK | Error]
Data [RPC Request pt.2]     -->
                            <--       Status [OK | Error]
Data [RPC Request pt.3]     -->
                            <--       Status [OK | Error]
                            <--       Data [RPC Response]
Status [OK | Error]         -->
-----------------------------+--------------------------- (3)
Heartbeat                   -->
                            <--       Heartbeat
Heartbeat                   -->
                            <--       Heartbeat
-----------------------------+---------------------------
Control [Stop RPC]          -->
                            <--       Status [OK | Error]
(Module disconnected)        |
                             |        (No activity within Tto
                             |            return to start)

(1) The module MUST confirm all implicitly requested frames (e.g. DATA frames containing RPC responses) with a STATUS frame.
(2) RPC requests larger than 64 bytes are split into multiple frames. Every DATA frame MUST be confirmed with a STATUS frame.
(3) When the module has no data to send, it MUST send HEARTBEAT frames with a period < Tto in order to maintain the connection.
    The host SHALL respond with a HEARTBEAT frame each time.
```

## Error detection

Error detection is implemented via adding an extra checksum byte to every frame (see above).

The checksum is calculated by bitwise XOR-ing every byte in the frame (excluding the checksum byte itself), with an initial value of 0.

### Error recovery behaviour

In the event of a detected error, the concerned side MUST cease all communications and reset to initial state. The other side will then experience
a communication timeout and the connection will be re-established automatically.
