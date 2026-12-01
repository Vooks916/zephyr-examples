# Microchip Logo Standalone Capacitive Touch Button demo

Uses the Peripheral Touch Controller (PTC) of the SAM D21 or SAM E51 to
detect touch on the standalone capacitive touch button underneath the
Microchip logo on the Curiosity Nano Explorer and displays the button
state, current sensor reading, and reference value on the 128 x 64 OLED
display.

- SAM D21 Curiosity Nano: open-source Adafruit FreeTouch PTC driver.
- SAM E51 Curiosity Nano: Microchip QTouch library, see
  [src/qtouch/README.md](src/qtouch/README.md).

## Setup and Wiring

The touch sensor (J404 SENSOR, labeled TS4) must be wired to a pin that is
a PTC Y line. The pin differs between the two boards.

| Board | MCU pin | PTC line | Explorer socket position |
|-------|---------|----------|--------------------------|
| SAM D21 Curiosity Nano | PA02 | Y0 | ADC0 |
| SAM E51 Curiosity Nano | PA03 | Y0 | IO 36 (DAC LDAC) |

PA02 has no PTC line on the SAM E51, so the D21 wiring does not work there.

On the Curiosity Nano Explorer board, SAM D21:
1. Connect a jumper wire from ADC0 to the SENSOR pin at J404.
2. Remove the pin jumper connecting ADC0 and SW1.

On the Curiosity Nano Explorer board, SAM E51:
1. Connect a jumper wire from IO 36 to the SENSOR pin at J404.
2. Remove the pin jumper connecting IO 36 and DAC LDAC.

Leave the J404 SHIELD pin unconnected and do not fit a jumper cap across
J404. The jumper wire is part of the sensor, so touching it also registers
as a touch; keep it short and away from your hand.

## How to Build and Flash

From the Zephyr workspace:

```shell
west build --pristine -b samd21_cnano path/to/logo_touch
west flash --target atsamd21g17d
```

```shell
west build --pristine -b same51_cnano path/to/logo_touch
west flash
```

## Notes

The SAM D21 build uses files from the open-source
[Adafruit FreeTouch library](https://github.com/adafruit/Adafruit_FreeTouch)

- `adafruit_ptc.c`
- `adafruit_ptc.h`
- `samd21_ptc_component.h` (modified)

The SAM E51 build uses Microchip's QTouch files in `src/qtouch/config/touch/`,
including precompiled libraries. They are under Microchip's software license
([src/qtouch/config/touch/LICENSE.md](src/qtouch/config/touch/LICENSE.md)),
not Apache-2.0, and may only be used with Microchip devices.
