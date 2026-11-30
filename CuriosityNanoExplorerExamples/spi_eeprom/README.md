# 25CSM04 SPI EEPROM

This program uses the 25CSM04 SPI EEPROM to store a code that puts the program in
an "unlocked state". The joystick is used to enter the code by going either up,
down, left, or right. The last 4 directions provided by the joystick is used as
the code. If the user has not previously entered a code, the default code is:
up right down left (U R D L).

## Supported boards

| Board | Overlay |
|---|---|---|
| SAM D21 Curiosity Nano (`samd21_cnano`) | `boards/samd21_cnano.overlay` |
| SAM E51 Curiosity Nano (`same51_cnano`) | `boards/same51_cnano.overlay` |

Zephyr picks up `boards/<board>.overlay` automatically, so no extra build
arguments are needed.

## Building and flashing

From the Zephyr workspace:

```shell
west build -p -b samd21_cnano /path/to/zephyr-examples/spi_eeprom
west flash
```

Use `-b same51_cnano` for the SAM E51 Curiosity Nano.