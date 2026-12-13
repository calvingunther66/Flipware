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

Every COPROCESSOR frame MUST be confirmed with a `STATUS` frame (`0x00` OK on success, `0x01` Unknown error if malformed or out of sequence).

| Header (1 byte) | Contents (9 to 65 bytes) | Checksum (1 byte) |
|-----------------|--------------------------|-------------------|
| 0x06            | Coprocessor chunk        | XOR checksum      |

The `Coprocessor chunk` contents SHALL have the following packed little-endian structure:

| Offset | Field         | Type              | Description                                                               |
|--------|---------------|-------------------|---------------------------------------------------------------------------|
| 0..1   | `job_id`      | `uint16_t` (LE)   | Sender-assigned job ID (`1..65535`). `0` is reserved for module `HELLO`.  |
| 2      | `task_type`   | `uint8_t`         | Task identifier (see table below).                                        |
| 3      | `flags`       | `uint8_t`         | Bitmask of `ExpansionFrameCoprocFlag` bits.                               |
| 4..5   | `chunk_seq`   | `uint16_t` (LE)   | Zero-based index of this chunk within the message.                        |
| 6..7   | `chunk_total` | `uint16_t` (LE)   | Total number of chunks in this message (`>= 1`).                          |
| 8      | `payload_len` | `uint8_t`         | Payload byte length in this chunk (`0x00 ... 0x38`, max 56 bytes).        |
| 9..    | `payload`     | `uint8_t[0..56]`  | Chunk payload bytes (valid up to `payload_len`).                          |

#### Coprocessor flags

| Bit | Mask   | Name                              | Meaning                                                                  |
|-----|--------|-----------------------------------|--------------------------------------------------------------------------|
| 0   | `0x01` | `ExpansionFrameCoprocFlagRequest` | Set on Flipper → module requests; clear on module → Flipper results.     |
| 1   | `0x02` | `ExpansionFrameCoprocFlagFirst`   | Set on the first chunk (`chunk_seq == 0`) of a message.                  |
| 2   | `0x04` | `ExpansionFrameCoprocFlagLast`    | Set on the final chunk (`chunk_seq == chunk_total - 1`) of a message.    |
| 3   | `0x08` | `ExpansionFrameCoprocFlagError`   | Set on a result chunk to indicate the job failed; payload is undefined.  |

#### Coprocessor task types

| `task_type` | Constant                         | Description                                                         |
|-------------|----------------------------------|---------------------------------------------------------------------|
| `0x00`      | `CoprocTaskCrc32`                | IEEE 802.3 CRC-32 (pipeline smoke test; has local fallback).        |
| `0x01`      | `CoprocTaskCompressHeatshrink`   | Heatshrink LZSS compression (has local fallback).                   |
| `0x02`      | `CoprocTaskDecompressHeatshrink` | Heatshrink LZSS decompression (has local fallback).                 |
| `0x03`      | `CoprocTaskHidInject`            | Reserved for module USB HID actuation (no local fallback).          |
| `0x04`      | `CoprocTaskGpio`                 | Remote VGM breakout GPIO expander (3-byte records; no fallback).    |
| `0xFF`      | `COPROC_TASK_HELLO`              | Module capability hello announcement (protocol v2).                 |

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
| 10..11 | `reserved`         | `uint16_t` (LE) | Reserved (`0`).                                                        |
| 12..15 | `baud_rate`        | `uint32_t` (LE) | Optional; negotiated UART baud rate (e.g. `2000000`).                  |

When a stock VGM `0.1.0` connects (at `1,843,200` baud), it sends no `COPROC_TASK_HELLO` frame, so `coproc_supports()` returns `false` for all tasks, `coproc_run()` skips UART offload and uses local fallbacks (or fails fast), and HDMI screen mirroring over RPC continues uninterrupted. For backward compatibility with Flipware VGM protocol v1 firmware (and FlipperEmu), a module that negotiates `2,000,000` baud without sending `COPROC_TASK_HELLO` is treated as protocol v1 (supporting tasks `0..4`); if a v2 `COPROC_TASK_HELLO` arrives on the same connection, its explicit `task_mask` takes precedence. Capabilities are automatically invalidated whenever the expansion module disconnects or reconnects.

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
