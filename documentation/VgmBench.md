# VGM Bench

A small electronics bench for the Video Game Module: a logic analyzer with 11 channels, a two-channel scope and a signal generator, on the Flipper's own screen, on HDMI, or on a computer with PulseView. It needs Flipware's firmware on the module (`vgm info` on the CLI shows its version).

> **3.3 V signals only.** The module's pins go straight to its RP2040 chip, which has no protection. A 5 V signal, an RS-232 port (up to ±15 V) or a car's wiring destroys it. Use a level shifter for anything that isn't 3.3 V logic, and connect the grounds of both sides before the signals.

## Pins

The bench uses the breakout pins of the module.

| GPIO           | Logic | Generator    | Scope | Note                     |
|----------------|-------|--------------|-------|--------------------------|
| 16, 17, 22, 23 | yes   | yes          | no    |                          |
| 26, 27, 28, 29 | yes   | yes          | yes   | analog inputs, 0 to 3.3 V |
| 21             | yes   | yes          | no    | also drives the module's LED |
| 24, 25         | yes   | no clock/PWM | no    | also drive the module's LED |

Unconnected pins pick up noise. That is normal, and the app only shows the pins that you chose.

## The app

**Apps > GPIO > VGM Bench**. The first screen repeats the 3.3 V warning.

### Logic Analyzer

Choose the pins, the speed (samples per second), how many samples to take, and what to wait for. "Before it" is the part of the capture that comes before the trigger. OK on **Capture** starts it; **Stop** shows what there is so far.

The fastest speeds are for pins that are close together: 126 MHz for GPIO 16 to 23 or 22 to 29, 63 MHz for a mix from both ends.

Take at least four samples per bit, better ten: 1 MHz for a UART at 115200 baud, 2 or 5 MHz for I2C at 400 kHz.

| Button                 | Waveform                                              |
|------------------------|-------------------------------------------------------|
| Left, Right            | move the signal under the cursor (the dotted line)    |
| Left, Right, held      | go to the previous or next edge of the selected pin   |
| Up, Down               | zoom in and out                                       |
| Up, Down, held         | select a pin; its frequency and duty are at the top right |
| OK                     | menu: decode, show all, go to the trigger, save       |
| OK, held               | set a mark; the time at the top left counts from it   |

**Decode** reads UART, I2C, SPI and 1-Wire. What it found shows below the waveform and as a list, where OK jumps to the place. **Save as VCD** writes a file to `apps_data/vgm_bench/captures` that PulseView and GTKWave open.

Captures are compressed, so quiet signals can be long and busy ones fill the memory sooner. The menu says "memory full" when the end is missing.

### Oscilloscope

| Button      | Scope                             |
|-------------|-----------------------------------|
| Left, Right | time per division                 |
| Up, Down    | trigger level                     |
| OK          | hold the picture, and go on       |
| OK, held    | inputs, trigger, range            |

The module's converter takes 500,000 samples per second, shared by the inputs. Signals up to about 50 kHz look right; for faster ones use the logic analyzer.

### Signal Generator

A clock with adjustable duty, UART, I2C and SPI messages, or the last capture again. The output goes on while you use the analyzer or the scope, so one wire from an output to an input is enough to try everything. It stops with **Stop Output** or when you leave the app. I2C lines are only pulled low, as on a real bus, so they need pull-up resistors.

### Big Screen

The pins 16 to 29 live on HDMI and in the USB viewer (`/vgm/` on the website or `scripts/vgm_display.py`), eight at a time, with frequency and duty. The Flipper is the remote control: Left and Right change the time per division, Up and Down choose a pin, OK sets a trigger on it (rising, falling, off) and holding OK stops the picture. With a keyboard on the viewer the same is on the arrow keys, Enter and Space, and Esc closes it.

## PulseView

Connect the module's USB-C port to a computer. The serial port called `VGM Logic` speaks the protocol of the Raspberry Pi Pico driver: in PulseView, connect to a device, choose **RaspberryPI PICO**, the serial port, and scan. Take a nightly build of PulseView, because the last release doesn't have that driver. While a computer uses the analyzer, the app says that the module is busy.

## CLI

`vgm la [samples per second] [samples]` captures all pins and prints what each did: a quick check that module, link and wiring work.

```
>: vgm la 1000000 100000
100000 samples at 1000000 Hz
GPIO 16: 1734 edges, high 61%, 9102 Hz
...
```

## Writing a decoder

Decoders are plugins on the SD card, `apps_data/vgm_bench/plugins/bench_*.fal`. The interface is `applications/system/vgm_bench/plugins/bench_decoder.h`: a decoder names its inputs and settings and turns stretches of levels into notes. `one_wire.c` is the shortest one to copy. `tests/host/vgm_bench/run.sh` checks the decoders on a computer.
