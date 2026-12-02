# Microphone Demo

This sample application reads the analog input from the mic circuit peripheral on the Curiosity Nano Explorer. The sound level is measured and displayed on the 128 x 64 OLED as a peak-to-peak (PK-PK) value along with a volume bar visualizer.

**peak-to-peak** - the difference between the highest and lowest raw ADC values within a given period

## Microphone Circuit Summary (Microchip Technology)

A MEMS microphone is available as an analog input peripheral on the Explorer and is connected to its amplifier through the 1x2 pin header J206.

The dual operational amplifier MCP6022 is used to amplify the signal from the microphone with three selectable gain stages. The gain stages are 1, 221 (low) and 1001 (high), selectable using the slide switch S200.

## Build and Flash

From the Zephyr workspace:

**SAM D21 Curiosity Nano:**
```shell
west build -p always -b samd21_cnano path/to/microphone
```

**SAM E51 Curiosity Nano:**
```shell
west build -p always -b same51_cnano path/to/microphone
```

Flash the Application:

```shell
west flash
```
