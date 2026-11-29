# Capacitive Touch Demo

This sample application uses the capacitive touch peripheral on the Curiosity Nano Explorer. The 128 x 64 OLED displays which buttons (SW1, SW2, SW3) are currently being pressed, with simultaneous button presses supported.

The capacitive touch buttons are configured as GPIO inputs in the devicetree overlay. Input is detected when a button is pressed. In `main.c`, the button states are checked every 50 milliseconds, and the OLED display is updated when a button state changes.

## Tactile and Touch Buttons Summary

Three tactile and three touch buttons are available as user inputs on the Explorer. The buttons are connected in a group of one LED, one tactile, and one touch button. Pressing any button in the same group will assert the same signal and activate the LED.

## How to Build and Flash

From the Zephyr workspace:

**SAM D21 Curiosity Nano:**
```shell
west build -p always -b samd21_cnano path/to/capacitive_touch
```

**SAM E51 Curiosity Nano:**
```shell
west build -p always -b same51_cnano path/to/capacitive_touch
```

Flash the Application:

```shell
west flash
```
