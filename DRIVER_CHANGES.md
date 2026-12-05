# Changes to Zephyr Drivers and the Atmel HAL

Bringing up the example applications on the SAM D21 and SAM E51 Curiosity Nano boards required
changes to three existing Zephyr drivers and to the `hal_atmel` module. This page summarizes each
change, the problem it solves and where to find it.

None of these changes have been submitted upstream yet.

| Area | File | Boards affected | Commit |
|---|---|---|---|
| ADC | `drivers/adc/adc_sam0.c` | SAM D21, SAM E51 (all SAM0) | [`9285114`](https://github.com/Vooks916/zephyr/commit/928511400bc12e8142f8f09883fc77f7a18c60bb) |
| SPI | `drivers/spi/spi_mchp_sercom_g1.c` | SAM E51 | [`243defc`](https://github.com/Vooks916/zephyr/commit/243defce0262ea92b4337a41ee2176210c34a2bf) |
| LED strip | `drivers/led_strip/ws2812_gpio.c`, `Kconfig.ws2812` | SAM D21, SAM E51 | [`3d4547c`](https://github.com/Vooks916/zephyr/commit/3d4547c4fa8c7b7d15ffd4baa1b9bd2cc0d92020) |
| HAL | `hal_atmel`: `asf/sam0/include/samd21/` | SAM D21 | [Zbezzant/hal_atmel, `demo` branch](https://github.com/Zbezzant/hal_atmel/tree/demo) |

All Zephyr changes are on the `demo` branch of [Vooks916/zephyr](https://github.com/Vooks916/zephyr/tree/demo).

## ADC: keep each channel's configuration (`adc_sam0.c`)

**Problem.** `adc_channel_setup()` wrote the channel's input, reference and sampling settings
straight to the ADC registers. The SAM0 ADC has only one set of these registers, so setting up a
second channel overwrote the first. An application that reads more than one input, such as the
potentiometer and the microphone in `bopit_game`, read the wrong input on every channel except the
last one set up.

**Change.**
- `adc_sam0_channel_setup()` now computes the `INPUTCTRL`, `REFCTRL` and `SAMPCTRL` values and the
  differential flag, and stores them per channel in the driver data. It no longer touches the
  hardware.
- A new `adc_sam0_apply_channel()` writes the stored values to the registers when a read starts.
  It keeps the existing handling for parts where the reference can only be changed while the ADC
  is disabled, and for the reference glitch workaround.
- `start_read()` returns `-EINVAL` if the requested channel was never set up, and
  `channel_setup()` returns `-EINVAL` for a channel ID of 32 or more.

The driver still converts only one channel per read; channel scanning remains unsupported.

## SPI: SERCOM SPI fixes on the SAM E51 (`spi_mchp_sercom_g1.c`)

Found while bringing up the `microsd` example, where the SD card failed to initialize.

**Problem 1.** `spi_configure()` disabled the SERCOM at the start of every transfer and re-enabled
it, even when the configuration had not changed. Disabling the peripheral between transfers
disturbs the bus between commands of a multi-transfer transaction such as SD card initialization.

**Change.** The driver now returns early when the configuration is unchanged, and only disables
the SERCOM when it actually has to reprogram it.

**Problem 2.** In `spi_transceive_interrupt()`, the receive buffer was drained before a transfer
but the buffer overflow flag (`STATUS.BUFOVF`) was left set, so the next transfer could start with
a stale overflow error.

**Change.** `BUFOVF` is cleared after the receive buffer is drained.

## LED strip: WS2812 GPIO driver support for SAM0 PORT (`ws2812_gpio.c`)

Needed for the RGB ring on the Curiosity Nano Explorer (`rgb_ring`, `bopit_game`).

**Problem.** The bit-banged `worldsemi,ws2812-gpio` driver only supported Nordic nRF SoCs. Its
inline assembly assumed the nRF GPIO register layout (`OUTCLR` 4 bytes after `OUTSET`), and the
driver unconditionally used the nRF clock control API.

**Change.**
- The register offsets are selected per SoC family. On SAM0 the base address is `PORT.OUTCLR`
  (offset `0x14`) and `OUTSET` follows 4 bytes later, so both store offsets stay small and
  non-negative, as the Thumb `STR` immediate encoding requires.
- The nRF clock control include and the HFCLK request/release are compiled only for Nordic SoCs.
- The bit loop moved into a separate `send_bits()` function. On SAM0 it is placed in RAM
  (`__ramfunc`), because flash wait states otherwise stretch the NOP delays and break the WS2812
  timing. The pulse widths still come from the existing `CONFIG_DELAY_T*` options.
- `Kconfig.ws2812`: `WS2812_STRIP_GPIO` now also depends on `SOC_FAMILY_ATMEL_SAM0` or
  `SOC_FAMILY_MICROCHIP_SAM_D5X_E5X`, and selects `GPIO`.

Behavior on nRF SoCs is unchanged.

## HAL: SAMD21G17D device headers (`hal_atmel`)

The SAM D21 Curiosity Nano uses the SAMD21G17D, which upstream `hal_atmel` did not include. We
added the device header `samd21g17d.h`, its PIO definitions, and the `variant_d` component and
instance headers for EVSYS, NVMCTRL, PM, PORT and TCC (including `TCC3`). This fork is the
`demo` branch of [Zbezzant/hal_atmel](https://github.com/Zbezzant/hal_atmel/tree/demo), and the
Zephyr fork's `west.yml` points to it.
