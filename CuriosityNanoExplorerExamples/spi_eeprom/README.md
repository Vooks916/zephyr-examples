# 25CSM04 SPI EEPROM

This program uses the 25CSM04 SPI EEPROM to store a code that puts the program in
an "unlocked state". The joystick is used to enter the code by going either up,
down, left, or right. The last 4 directions provided by the joystick are used as
the code. If the user has not previously entered a code, the default code is:
UP RIGHT DOWN LEFT (U R D L). To set the code to the last 4 directions currently
entered, the user must press the button SW3.

## Supported boards

| Board | Overlay |
|---|---|---|
| SAM D21 Curiosity Nano (`samd21_cnano`) | `boards/samd21_cnano.overlay` |
| SAM E51 Curiosity Nano (`same51_cnano`) | `boards/same51_cnano.overlay` |

Zephyr picks up `boards/<board>.overlay` automatically, so no extra build
arguments are needed.

## How it works

This overlay adds an `eeprom` node under SERCOM1 for both the SAM D21 and the
SAM E51, since SERCOM1 is the default for SPI communication. The overlay also
adds a `ssd1306` node under SERCOM4 for the SAM D21 and under SERCOM2 for the 
SAM E51, since these are the defaults for I2C communication for each of the boards.

`src/main.c` gets both of these nodes using DEVICE_DT_GET(...) and also gets the
`i2c_bus` in the same way. The i2c_bus device is used to configure the I/O
Expander 2 to set the joystick pins as an input and enables all pull-up resistors.

The eeprom node is used along with Zephyr's EEPROM API to read and write to the
25CSM04. On startup, main will read from EEPROM at address 0x0000, and if the
EEPROM has never been written to, it will read 0xFFFF and set the initial
password to 0x0123. UP corresponds to the value 0x0, RIGHT corresponds to 0x1,
DOWN corresponds to 0x2, and LEFT corresponds to 0x3. Since none of these values
correspond to 0xF, once a password is set it will never be able to read 0xFFFF
again and therefore never set the initial password back to 0x0123. To write a new 
password, the user must press SW3 and the last 4 inputs will be written to EEPROM
address 0x0000.

The ssd1306 node is used along with Zephyr's CFB API to write to the OLED display.
The OLED will display either "LOCKED" or "UNLOCKED" and also display the last 4
inputs. Upon powerup, there will not have been 4 inputs entered yet and this is
represented by the letter "E" for empty, but once the user starts putting in 
inputs, the last 4 inputs will be represented by "U" for UP, "R" for RIGHT, "D"
for DOWN, and "L" for LEFT.

## Building and flashing

From the Zephyr workspace:

```shell
west build -p -b samd21_cnano /path/to/zephyr-examples/spi_eeprom
west flash
```

Use `-b same51_cnano` for the SAM E51 Curiosity Nano.