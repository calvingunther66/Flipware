# Video Game Module USB Display Stream Protocol

Flipware's Video Game Module (VGM) firmware streams its 320×240 desktop framebuffer over a dedicated USB-C CDC interface (`VGM Display`) and accepts keyboard and pointer input back over the same port. This lets any computer act as the VGM's display, keyboard, and mouse — including zero-install viewing in Chromium browsers at `/vgm/` via Web Serial.

## USB Interface

Flipware VGM firmware enumerates as a composite USB device (`VID 0x2E8A`, `PID 0x000B`, product `"VGM"`) with three functions:

| Interface | Function        | String Descriptor | Purpose                             |
|-----------|-----------------|-------------------|-------------------------------------|
| 0 / 1     | CDC ACM #0      | `VGM CLI`         | Debug / CLI serial console          |
| 2         | HID             | `VGM HID`         | Keyboard and mouse HID injection    |
| 3 / 4     | CDC ACM #1      | `VGM Display`     | Desktop framebuffer & input stream  |

### Connection Lifecycle

1. The host opens the second CDC port (`VGM Display`) and asserts **DTR** (`dataTerminalReady: true`). TinyUSB's `tud_cdc_n_connected()` remains `false` until DTR is asserted.
2. When DTR transitions high, the VGM resets its row-diff cache and sends a `HELLO` packet followed by every changed row (`ROW`) and a `FRAME` marker (~30 FPS, 33 ms scan interval).
3. The host may send `REFRESH` at any time (for example immediately after opening the port) to request a fresh `HELLO` and full-frame repaint.

## Frame Format

All messages in both directions share the same 5-byte binary header:

```
+--------+--------+---------+------------+--------------------+
| 0xA5   | 0x5A   | type:u8 | len:u16 LE | payload[len]       |
+--------+--------+---------+------------+--------------------+
```

- `0xA5 0x5A`: 2-byte sync magic. Receivers resynchronize by scanning for `0xA5 0x5A` on stream start or framing errors.
- `type`: 1-byte message type (`0x01..0x03` device → host, `0x10..0x13` host → device).
- `len`: 2-byte unsigned little-endian payload length in bytes.
- `payload`: `len` bytes of message-specific data.

## Device → Host Messages

### `0x01` `HELLO`

Announces framebuffer dimensions and the RGB888 color palette.

| Offset        | Field        | Type             | Description                                       |
|---------------|--------------|------------------|---------------------------------------------------|
| 0..1          | `w`          | `uint16_t` (LE)  | Framebuffer width in pixels (default `320`).      |
| 2..3          | `h`          | `uint16_t` (LE)  | Framebuffer height in pixels (default `240`).     |
| 4..5          | `n`          | `uint16_t` (LE)  | Number of palette entries.                        |
| 6..6+3n-1     | `palette[n]` | `uint8_t[3 * n]` | `n` RGB888 triples (`R`, `G`, `B`) expanded from RGB565. |

### `0x02` `ROW`

Sends one modified horizontal scanline compressed with run-length encoding (RLE). Only rows whose FNV-1a hash changed since the previous scan are transmitted.

| Offset | Field       | Type            | Description                                                |
|--------|-------------|-----------------|------------------------------------------------------------|
| 0..1   | `y`         | `uint16_t` (LE) | Zero-based scanline index (`0 .. h - 1`).                  |
| 2..    | `rle_pairs` | `(u8, u8)[]`    | Repeated `(count, palette_index)` pairs (`count` in `1..255`) totaling `w` pixels. |

### `0x03` `FRAME`

Marks the end of one framebuffer scan; the host should present the updated canvas.

| Offset | Field | Type            | Description                                 |
|--------|-------|-----------------|---------------------------------------------|
| 0..1   | `seq` | `uint16_t` (LE) | Wrapping frame sequence counter.            |

## Host → Device Messages

### `0x10` `REFRESH`

Empty payload (`len = 0`). Forces the VGM to resend `HELLO` and invalidate all row hashes so the next scan transmits the entire framebuffer.

### `0x11` `KEY`

Sends a navigation key press to the VGM desktop.

| Offset | Field   | Type      | Description                                         |
|--------|---------|-----------|-----------------------------------------------------|
| 0      | `key`   | `uint8_t` | Key code (`USB_DISPLAY_KEY_*`, see table below).    |
| 1      | `flags` | `uint8_t` | Bit 0 (`0x01`): long press; bits 1..7 reserved (`0`). |

| Code | Constant                    | Browser Key        |
|------|-----------------------------|--------------------|
| `1`  | `USB_DISPLAY_KEY_UP`        | `ArrowUp`          |
| `2`  | `USB_DISPLAY_KEY_DOWN`      | `ArrowDown`        |
| `3`  | `USB_DISPLAY_KEY_LEFT`      | `ArrowLeft`        |
| `4`  | `USB_DISPLAY_KEY_RIGHT`     | `ArrowRight`       |
| `5`  | `USB_DISPLAY_KEY_ENTER`     | `Enter`            |
| `6`  | `USB_DISPLAY_KEY_ESC`       | `Escape`           |
| `7`  | `USB_DISPLAY_KEY_TAB`       | `Tab`              |
| `8`  | `USB_DISPLAY_KEY_BACKSPACE` | `Backspace`        |
| `9`  | `USB_DISPLAY_KEY_SHIFT_TAB` | `Shift+Tab`        |

### `0x12` `CLICK`

Sends a pointer click in framebuffer pixel coordinates.

| Offset | Field    | Type            | Description                                  |
|--------|----------|-----------------|----------------------------------------------|
| 0..1   | `x`      | `uint16_t` (LE) | X coordinate (`0 .. w - 1`).                 |
| 2..3   | `y`      | `uint16_t` (LE) | Y coordinate (`0 .. h - 1`).                 |
| 4      | `button` | `uint8_t`       | Mouse button (`0` = primary/left).           |

### `0x13` `WHEEL`

Sends a vertical scroll step.

| Offset | Field   | Type     | Description                                          |
|--------|---------|----------|------------------------------------------------------|
| 0      | `delta` | `int8_t` | Signed scroll step (`+1` = down one row, `-1` = up). |

## Browser Viewer Privacy Model

The official browser viewer at `/vgm/` decodes all frames and encodes all input locally in the browser using the Web Serial API. No framebuffer pixels, keystrokes, or device identifiers are sent to any external server.
