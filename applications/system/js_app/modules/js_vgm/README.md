The files imu.c and imu.h, and lib/icm42688p, are from https://github.com/flipperdevices/flipperzero-game-engine.git

Please see that file for the license.

## GPIO expander (Flipware)

`present()`, `gpioMode()`, `gpioWrite()`, `gpioRead()` and `gpioAdc()` drive the
VGM's breakout GPIO through the coproc `CoprocTaskGpio` task
(`applications/services/coproc/coproc.h`). They need the matching VGM firmware.

- Pins are RP2040 GPIO numbers. Only the breakout pins 16, 17 and 21-29 are
  accepted (ADC on 26-29). The VGM refuses every other pin, so the expansion
  UART and the DVI pins can't be touched.
- GPIO 21, 24 and 25 are also the VGM's RGB LED.
- Each call is one round trip over the expansion link and throws if the VGM
  doesn't answer or refuses the request.

```js
let vgm = require("vgm");
if (vgm.present()) {
    vgm.gpioMode(16, "out");
    vgm.gpioMode(17, "down");
    vgm.gpioWrite(16, true);
    print(vgm.gpioRead(17)); // true with 16 and 17 jumpered
    print(vgm.gpioAdc(26), "mV");
}
```

`gpioReadMany()` and `gpioWriteMany()` do several pins in one round trip, and
`gpioWatch()` and `gpioNextEdge()` get level changes from the module.

## Buses and PWM (Flipware)

`i2c()`, `spi()`, `uart()` and `pwm()` are on the same pins, through
`CoprocTaskBus` (`applications/services/coproc/coproc_bus.h`). What a script
opened is closed when it ends.

```js
let vgm = require("vgm");
let i2c = vgm.i2c(16, 17); // SDA, SCL
print("devices:", i2c.scan().length);
let id = i2c.writeRead(0x76, [0xD0], 1); // chip ID of a BME280
if (id !== undefined) print("chip", Uint8Array(id)[0]);
```

The CLI has the same things: run `vgm` to list them.
