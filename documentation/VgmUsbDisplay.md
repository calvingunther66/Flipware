# Video Game Module USB Display Stream Protocol

Flipware's Video Game Module (VGM) firmware streams its 320×240 desktop framebuffer over a dedicated USB-C CDC interface (`VGM Display`) and accepts keyboard and pointer input back over the same port. This lets any computer act as the VGM's display, keyboard, and mouse, with one of two viewers:

- **Browser:** [flipware-fw.dev/vgm](https://flipware-fw.dev/vgm/) in Chrome, Edge, and other Chromium browsers. Nothing to install.
- **Script:** `python3 scripts/vgm_display.py` on Linux, macOS, and Windows (see [Computer Viewer](#computer-viewer)).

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
- `type`: 1-byte message type (see [Message Types](#message-types)).
- `len`: 2-byte unsigned little-endian payload length in bytes.
- `payload`: `len` bytes of message-specific data.

### Message Types

| Range          | Direction     | Use                                                       |
|----------------|---------------|-----------------------------------------------------------|
| `0x01..0x0F`   | Device → host | Screen: `HELLO`, `ROW`, `FRAME`                           |
| `0x10..0x1F`   | Host → device | Input: `REFRESH`, `KEY`, `CLICK`, `WHEEL`, `TEXT`         |
| `0x20..0x2F`   | Device → host | Reserved for the VGM Bench                                |
| `0x30..0x3F`   | Host → device | Reserved for the VGM Bench                                |

Both sides skip a message of a type they do not know, so a type can be added without breaking an older viewer or older firmware. The firmware takes messages of up to 64 bytes, header included.

## Device → Host Messages

### `0x01` `HELLO`

Announces framebuffer dimensions and the RGB888 color palette.

| Offset        | Field        | Type             | Description                                       |
|---------------|--------------|------------------|---------------------------------------------------|
| 0..1          | `w`          | `uint16_t` (LE)  | Framebuffer width in pixels (default `320`).      |
| 2..3          | `h`          | `uint16_t` (LE)  | Framebuffer height in pixels (default `240`).     |
| 4..5          | `n`          | `uint16_t` (LE)  | Number of palette entries.                        |
| 6..6+3n-1     | `palette[n]` | `uint8_t[3 * n]` | `n` RGB888 triples (`R`, `G`, `B`) expanded from RGB565. |
| 6+3n          | `version`    | `uint8_t`        | Optional: protocol version, `1`.                  |
| 7+3n..8+3n    | `caps`       | `uint16_t` (LE)  | Optional: what the firmware takes. Bit 0 (`0x01`): `TEXT`. Bit 1 (`0x02`): `CLICK` with the middle and right button. |

Firmware from before the version byte sends the palette only; a viewer takes that as `caps = 0`. The palette can change while the desktop runs (another colour theme): the VGM then sends `HELLO` again, followed by every row.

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
| 4      | `button` | `uint8_t`       | Mouse button: `0` left, `1` middle, `2` right. |

### `0x13` `WHEEL`

Sends a vertical scroll step.

| Offset | Field   | Type     | Description                                          |
|--------|---------|----------|------------------------------------------------------|
| 0      | `delta` | `int8_t` | Signed scroll step (`+1` = down one row, `-1` = up). |

### `0x14` `TEXT`

Characters typed on the computer's keyboard, for names and for the Flipper's own text inputs. Send it only when `HELLO` had `caps` bit 0.

| Offset | Field     | Type           | Description                                              |
|--------|-----------|----------------|----------------------------------------------------------|
| 0..    | `text`    | `uint8_t[]`    | 1 to 59 characters of printable ASCII (`0x20..0x7E`), no terminator. |

## Computer Viewer

`scripts/vgm_display.py` needs Python 3.9 or newer, pyserial (`python3 -m pip install pyserial`) and, for its window, Tkinter. Tkinter comes with Python on Windows and macOS; on Debian and Ubuntu it is `sudo apt install python3-tk`. On Linux, your user has to be allowed to open serial ports (usually the `dialout` group).

```
python3 scripts/vgm_display.py              # finds the VGM and opens the window
python3 scripts/vgm_display.py --list       # the VGM's ports, the display first
python3 scripts/vgm_display.py --port COM5 --scale 3
```

Both viewers send the same input:

| On the computer                             | On the VGM                                 |
|---------------------------------------------|--------------------------------------------|
| Arrows, Enter, Esc, Tab, Shift+Tab, Backspace | The same keys                              |
| Shift with an arrow, Enter, Esc, or Backspace | The same key, held (a long press)          |
| Letters, digits, and symbols                | Typed text                                 |
| Left, middle, and right click, wheel        | The same                                   |
| Ctrl+Plus, Ctrl+Minus                       | Nothing: they resize the script's window   |

The script's window waits for a VGM and finds it again after it was unplugged. Without a window, `--screenshot FILE.png` saves the picture and `--send ACTION` sends input (`key:NAME`, `long:NAME`, `click:X,Y[,BUTTON]`, `wheel:N`, `text:WORDS`; repeat it for several), which is how to check a VGM from a script:

```
python3 scripts/vgm_display.py --send key:tab --send key:down --screenshot files.png
```

## Browser Viewer Privacy Model

The official browser viewer at `/vgm/` decodes all frames and encodes all input locally in the browser using the Web Serial API. No framebuffer pixels, keystrokes, or device identifiers are sent to any external server.
