# Explorer Bop It! game

A "Bop It!" reaction game for the Curiosity Nano Explorer. The OLED shows an instruction in large
text, such as **TWIST / IT!**, the same instruction is *announced over the on-board speaker*, and
you have to do that action before the music runs out. The time bar on the OLED and the white
segments on the RGB ring show how much time is left.

Sound comes from the board's own sounder path - MCP4821 SPI DAC -> Class-D amplifier -> 8 ohm
speaker (Explorer user guide 7.2), the same hardware the `speaker` example drives. No external
buzzer and no wiring for audio.

- **Correct action:** the instruction's success jingle plays (it interrupts the drums), the ring
  flashes a rainbow and the next round starts.
- **Wrong action** (a different input fires) **or out of time:** the ending jingle interrupts
  whatever is playing, the game over screen shows the reason, your score and your best score, and
  the ring flashes red. The start prompt follows the ending jingle; after 1.5 s any input (or a
  logo touch) starts a new game. (On the SAM D21's slim clip set the ending jingle is compiled
  out - see "Flash budget" - and the start prompt follows the drums directly.)
- **On boot:** the start prompt plays over the start screen ("BOP IT! / Touch or press to start").

> **Status: written, NOT built, compiled or tested.** No build or hardware run was possible. Expect
> some compile fixes and threshold tuning on real hardware (see "Assumptions" and "Compile risks").

## Instructions and how they are detected

| OLED | Hardware | Detector (baseline captured at round start) |
|---|---|---|
| BOP IT! | **logo touch button**: the standalone capacitive sensor TS4 under the Microchip logo, wired to J404 SENSOR | the logo is touched while Bop It! is the target (forgiving: any touch measured between polls completes) |
| COVER IT! | VCNL4200 ambient light @0x51 | light **drops** by at least 50 % and at least 20 counts, 2 samples in a row |
| TOUCH IT! | capacitive pads SW1..SW3 (MCP23008 @0x24, GP5..GP7) | new press on any pad (pads already held at round start must be released first) |
| TWIRL IT! | joystick (MCP23008 GP0..GP3) | up, down, left **and** right each pressed at least once in the round |
| TWIST IT! | potentiometer, ADC AIN7 | change of at least 400 / 4095 in either direction |
| MOVE IT! | VCNL4200 proximity | proximity count **rises** by at least 30 counts or 50 % |
| WARM IT! | MCP9808 @0x1C | temperature **rises** by at least 0.375 °C (+3 s extra time) |
| SAY IT! | microphone, ADC AIN6 (branch `microphone`) | peak-to-peak level of a 64-sample window rises by at least 200 counts or 100 % |

BOP IT! doubles as the "any input" starter and restarter, and touching the logo during another
instruction is a wrong action. TWIST IT! and TWIRL IT! have no voice/success clips in `audio/`;
their voice slots and success fills are played as drums. On the SAM D21's slim clip set (see
"Flash budget") WARM IT! and SAY IT! join them. All thresholds and timings live in
`src/game_config.h`.

## How a round sounds

The clips in `audio/*.h` are 8000 Hz, 8-bit unsigned PCM header files. A sequencer thread in
`src/audio.c` streams them through the MCP4821 (12-bit, mid-scale = silence, volume set by
`AUDIO_VOLUME_SHIFT`). Game and music are locked together with the **audio anchor**: every time
drums1 starts, the sequencer publishes a timestamp and `game.c` takes that moment as the round
start, so every deadline lands exactly on a music boundary.

| Clip | Length | When it plays |
|---|---|---|
| `start.h` | 1175 ms | boot prompt, and after the ending jingle |
| `drums1.h` | 1375 ms | round intro; its first sample is the round anchor |
| `<instruction>voice.h` | 682 ms | slot 1: announces the target (TWIST/TWIRL: drums2 instead) |
| `drums2.h` | 682 ms | every following slot while you act |
| `<instruction>success.h` | 595 ms | on success, interrupts the drums (TWIST/TWIRL: drums2 fill) |
| `ending.h` | 2610 ms | game over, interrupts everything; `start.h` follows |

On the SAM D21 the slim clip set compiles out `ending.h` and the WARM/SAY voice+success pairs
(see "Flash budget"): game over goes straight to the start prompt, and WARM IT!/SAY IT! announce
and celebrate with drums2 fills, exactly like TWIST IT!/TWIRL IT!.

A round lasts `drums1` plus `ROUND_SLOTS` slots (slot 1 = voice, the rest = drums2 fills):

| Score | ROUND_SLOTS | Round window |
|---|---|---|
| 0-4 | 4 | 4103 ms |
| 5-9 | 3 | 3421 ms |
| 10+ | 2 | 2739 ms |

`extra_time_ms` (Warm it!, Twirl it!) is added after the last full slot. Success and failure
jingles preempt the drums; after a success the playlist holds until the next round's drums1.

## Board setup and wiring

**Audio: nothing to wire.** The MCP4821 DAC, the amplifier and the speaker are on the Explorer;
`SPEAKER ENABLE` (Explorer IO 12) is driven by the firmware through the `speaker-enable` alias.

**Logo touch button** (from the `logo_touch` example; the sensor must sit on a PTC Y line):

| Board | MCU pin / PTC line | Explorer socket | Wiring |
|---|---|---|---|
| SAM D21 Curiosity Nano | PA02, Y0 | ADC0 | wire ADC0 to the SENSOR pin at J404, and REMOVE the pin jumper connecting ADC0 and SW1 |
| SAM E51 Curiosity Nano | PA03, Y0 | IO 36 (DAC LDAC) | wire IO 36 to the SENSOR pin at J404, and REMOVE the pin jumper connecting IO 36 and DAC LDAC |

On the SAM E51 the freed DAC LDAC position must then be jumpered to **GND**, so the MCP4821 latches
its output register on every chip select edge: PA03 now belongs to the touch pad, so unlike the
`speaker` example the DAC node has no `ldac-gpios`. If the speaker produces only one stuck or
garbled sample per clip, check this jumper first. On the SAM D21, LDAC is not routed to a Nano pin
at all, so the DAC latches on CS; PA02 is the touch pad, so the SoC's own `&dac0` is disabled.

Leave the J404 SHIELD pin unconnected and do not fit a jumper cap across J404. The jumper wire is
part of the sensor, so touching it also registers as a touch; keep it short and away from your
hand.

## Supported boards and build

| Board | `-b` | PyOCD pack |
|---|---|---|
| SAM D21 Curiosity Nano | `samd21_cnano` | atsamd21g17d |
| SAM E51 Curiosity Nano | `same51_cnano` | atsame51j20a |

Use the repo's Zephyr fork (`capstone/demo`, see the top-level repo README). It contains the board
files and the SAM support for `ws2812-gpio`. Then:

```
west build -p always -b same51_cnano path/to/bopit_game
west flash
```

(`-b samd21_cnano` for the SAM D21 - but read "Flash budget" first.)

## Code layout

```
CMakeLists.txt  prj.conf  README.md
boards/samd21_cnano.overlay  boards/samd21_cnano.conf
boards/same51_cnano.overlay  boards/same51_cnano.conf
audio/*.h           the 16 clips: 8 kHz, 8-bit unsigned PCM
dts/bindings/       microchip,mcp4821.yaml (out-of-tree DAC binding, speaker example)
src/main.c          init + main loop (20 ms poll)
src/game.c/.h       state machine, timed by the audio anchor
src/game_config.h   all tunables, incl. the audio-anchored round window
src/ui.c/.h         OLED screens (CFB, picks the largest font that fits)
src/ring.c/.h       WS2812 animations (rainbow flash, countdown, fail, idle)
src/audio.c/.h      sequencer thread + playlist through the MCP4821 (see audio.h)
src/dac_mcp4821.c   MCP4821 DAC driver (from the speaker example)
src/hw/             one owner module per chip: ioexp.c (MCP23008), vcnl4200.c, analog.c (ADC)
src/inputs/         input.h (common interface, incl. INPUT_BOP), detector.c (baseline/threshold
                    helper), inputs.c (registry), input_<name>.c (one per instruction)
src/touch/          touch_backend.h + per-board logo-touch backend:
                    freetouch_backend.c + freetouch/ (SAM D21, Adafruit FreeTouch)
                    qtouch/ (SAM E51, Microchip QTouch - see qtouch/README.md)
                    touch_backend_stub.c (other boards: BOP IT! reports unavailable)
```

### Adding an input
1. Write `src/inputs/input_foo.c` that defines a `const struct bopit_input input_foo` with
   `verb`, `init`, `arm` (capture the baseline), `poll` (returns `INPUT_IDLE`, `INPUT_ACTIVITY` or
   `INPUT_COMPLETE`), plus optional `extra_time_ms`, `ignore_mask` and `can_fail`.
2. Add `INPUT_FOO` to `enum bopit_input_id` and the `extern` in `input.h`.
3. Add it to the registry in `inputs.c` and to `CMakeLists.txt`.
4. Optional: drop `<name>voice.h` / `<name>success.h` clips (8000 Hz, 8-bit unsigned PCM) into
   `audio/` and reference them in the `voice_clips[]` / `success_clips[]` tables in `audio.c`;
   without clips the drums play instead.

`INPUT_ACTIVITY` is for multi-step actions. For example, one joystick direction counts as "any
input" on the start screen and as a wrong action in other rounds, but it does not complete
"Twirl it!".

Inputs that fail `init()` (for example, a sensor that doesn't respond) are left out of the random
selection. The start screen then says "Some sensors off", and the console prints which ones. On a
board without a logo-touch backend (`touch_backend_stub.c`), BOP IT! drops out the same way.

## The SAM E51's shared ADC0 (QTouch + potentiometer + microphone)

The SAM E51's Peripheral Touch Controller is part of ADC0, and the logo_touch example simply
disables ADC0 for Zephyr. This game cannot: the potentiometer and microphone need it. ADC0 is
therefore kept enabled (its generic clock moved to the 8 MHz GCLK3 the QTouch configuration was
generated for), and access is serialized in `src/touch/qtouch/qtouch_backend.c`:

- Touch measurements run **on demand** from the game thread (`touch_backend_read()`), not from a
  background thread: the backend triggers `touch_timer_handler()`, pumps `touch_process()` until
  the measurement completes (with a timeout), then hands the reading to `input_bop.c`.
- Outside such a measurement window the ADC0 `RESRDY` interrupt is masked, so the QTouch library
  cannot steal the flag out from under the (polling) Zephyr ADC driver; the pot and microphone
  reads of `analog.c` run between measurements.
- Both sides run on the game thread, so the sharing is safe by construction. Expect a slightly
  longer poll tick whenever a touch measurement is taken.

## Merged overlays: per-board resources

| Function | SAM D21 | SAM E51 | Source example |
|---|---|---|---|
| Explorer I2C (OLED, MCP23008, VCNL4200, MCP9808) | SERCOM4 PA12/PA13 | SERCOM2 PA12/PA13 | ambient_light, joystick_oled, proximity_sensor, temperature_sensor, capacitive_touch |
| Potentiometer | `&adc` AIN7 (PA07), REF_INTERNAL | `&adc0` AIN7, REF_INTERNAL | potentiometer_reading |
| Microphone | `&adc` AIN6 (PA06), REF_VDD_1_2 | `&adc0` AIN6, REF_VDD_1 | microphone (branch) |
| RGB ring (8x WS2812B) | PA28, ws2812-gpio | PB04, ws2812-gpio | rgb_ring |
| Logo touch button | PA02 (PTC Y0) via ADC0 socket | PA03 (PTC Y0) via IO 36 | logo_touch |
| Speaker DAC (active) | SERCOM1 SPI PA16/17/19, CS PA27 (IO 26), EN PB02 (IO 12) | SERCOM1 SPI, CS PB05 (IO 26), EN PB14 (IO 12), LDAC->GND jumper | speaker |
| Console | SERCOM5 | SERCOM5 | board default |

## Flash budget (read this before building for the SAM D21)

The 16 clips total 108028 samples = **105.5 KiB of rodata**, on top of the Zephyr kernel, the
display/CFB stack, the LED strip driver, the touch backend and the game.

- **SAM E51 (1 MiB flash):** the full clip set is used; everything fits with room to spare.
- **SAM D21 (128 KiB flash):** measured on this exact app: with all 16 clips (105.5 KiB of
  rodata) the link fails with `region FLASH overflowed by 34704 bytes`. `src/audio.c` therefore
  selects a **slim clip set automatically** on the D21 (`BOPIT_ALL_CLIPS == 0`): `ending.h` and
  the Say it!/Warm it! voice+success pairs are compiled out, freeing 41302 bytes and leaving
  ~6.4 KiB of headroom. No action is needed; the game plays as described in "How a round sounds".

What the slim set sounds like: game over goes straight to the `start.h` prompt (no ending
jingle), and WARM IT!/SAY IT! announce and celebrate with `drums2` fills, exactly like
TWIST IT!/TWIRL IT!, which have no clips at all. These two were chosen because their sensors
(microphone, temperature) are the slowest to react, which hurts most as the round windows shrink.

Customising the trim (all in `src/audio.c`):

- build with `-DBOPIT_ALL_CLIPS=1` (e.g. `add_compile_definitions(BOPIT_ALL_CLIPS=1)`) to link
  the full set - only on a board with flash to spare;
- to swap which instructions lose their clips, move the `#if BOPIT_ALL_CLIPS` guards in
  `voice_clips[]` / `success_clips[]` (and their `#include` lines): a `NULL` entry is valid and
  plays a `drums2` fill instead; each dropped instruction frees ~10.2 KiB (voice 5454 + success
  ~4760 samples);
- `start.h`, `drums1.h` and `drums2.h` are referenced directly by the sequencer and are the last
  things to drop (dropping `drums1.h` also changes the round timing in `game_config.h`);
- `CONFIG_LOG=n` in `prj.conf` buys a few more KiB if a custom trim still does not fit.

## Conflicts and how they were resolved

1. **MCP23008 @ 0x24 had two owners.** `capacitive_touch` binds Zephyr's `microchip,mcp23008`
   GPIO driver plus `gpio-keys`. `joystick_oled` and `snake_game` read the same chip raw over I2C.
   The overlay node `ioexp2` has **no compatible**, and `src/hw/ioexp.c` reads all 8 bits for
   both the joystick and the touch pads. `CONFIG_INPUT` and `CONFIG_INPUT_GPIO_KEYS` were dropped.
2. **VCNL4200 is shared** by "Cover" (ambient light) and "Move" (proximity). Covering the sensor
   also raises the proximity count. Each of the two instructions ignores the other
   (`ignore_mask`).
3. **One ADC, two references.** The pot uses `ADC_REF_INTERNAL` and the mic uses `VDD_1_2` /
   `VDD_1`. Zephyr's `adc_sam0` driver writes the global `REFCTRL`/`INPUTCTRL` in
   `adc_channel_setup()` and converts one channel per sequence. `analog.c` therefore re-runs the
   setup whenever it switches channel, so each input keeps its example's exact configuration.
   *Assumption:* the SAME51 board uses a driver with the same per-call setup behaviour. If it uses
   the Microchip g1 ADC driver, check this.
4. **OLED compatible.** The examples use both `solomon,ssd1306b` (majority) and `solomon,ssd1306`.
   The game uses `ssd1306b`. If your tree rejects it, switch to the other one.
5. **joystick_oled restated SERCOM4/SERCOM2** (pinctrl with `input-enable`, clocks). The game
   relies on the board defaults, like the other 6 examples. If I2C reads fail on SAME51, copy the
   `input-enable` pinctrl block from `joystick_oled`.
6. **Heap:** the examples used 2048 to 8192 bytes. The game uses 4096 (the 1 KiB CFB frame buffer
   plus margin) in `prj.conf` and 8192 on SAME51 via `same51_cnano.conf`.
7. **MCP9808 sign bit:** the `temperature_sensor` example tests bit 5. According to the
   datasheet, the sign is bit 4, which `input_warm.c` uses.
8. **PA02/PA03 vs. the DACs.** On the D21, PA02 is the SoC DAC output *and* the touch pad, so
   `&dac0` is disabled (as in logo_touch) and sound comes from the on-board MCP4821 on SERCOM1 -
   no pin overlap with I2C, ADC or ring. On the E51, PA03 is the MCP4821's LDAC *and* the touch
   pad; the DAC node omits `ldac-gpios` and the LDAC position is jumpered to GND (see wiring).
9. **QTouch vs. the Zephyr ADC driver on the E51** - see the ADC0 section above.
10. **Audio pacing.** The `speaker` example paced samples with `k_busy_wait()` (a busy loop with a
    flat pitch). The game paces the 8 kHz stream against the 32768 Hz system tick with a
    fractional accumulator instead: exact average rate, steady pitch, and the CPU sleeps between
    samples (`CONFIG_SYS_CLOCK_TICKS_PER_SEC=32768` in `prj.conf`).

## Assumptions (where the repo is ambiguous)

- **Touch pads:** the "capacitive touch" pads are SW1..SW3 on MCP23008 GP7..GP5, as in both the
  capacitive_touch and joystick_oled examples.
- **Bop It! press detection is forgiving:** any touch of the logo while it is polled completes the
  round, even one already held at arm time. Strict edge-only detection would trade missed taps
  for held-press auto-completions; change `input_bop.c` if you want the opposite trade-off.
- **"Wrong action" policy** (all of it is in each input's descriptor):
  - **Bop it!** (`can_fail = true`): a logo touch during another instruction is a wrong action.
  - **Move it!** (`can_fail = false`): hands reaching for the board pass the proximity sensor.
  - **Say it!** (`can_fail = false`): the mic picks up joystick clicks and board taps.
  - **Warm it!** ignores Cover and Move.
  - Change these if you want a stricter game.
- **Warm it!** only detects a rise, so a sensor that is cooling down after a previous round never
  triggers. A thumb heats it slowly, so it gets 3 s of extra time.
- **Cover it!** needs some room light. In the dark, the baseline is too low for a 20-count drop.
- **Round timing:** audio-anchored windows (see the table above) replace the old fixed
  "4.0 s minus 150 ms per point" schedule; there is still a 250 ms settle time after each
  baseline.
- **No repeats:** the same instruction is not announced twice in a row (unless only one input
  works).
- **Volume:** clips are scaled down from the full 12-bit scale (`AUDIO_VOLUME_SHIFT` in
  `audio.c`); lower the shift if the little speaker distorts.

## Compile risks

- **Microchip QTouch files (E51)** are generated by MCC and under Microchip's license (see
  `src/touch/qtouch/config/touch/LICENSE.md`); `boards/same51_cnano.conf` enables
  `CONFIG_FPU`/`CONFIG_FP_HARDABI` for the precompiled libraries. Settings and regeneration:
  `src/touch/qtouch/README.md`.
- **MCP4821 binding** is an out-of-tree binding under `dts/bindings/`; the app directory is added
  to `DTS_ROOT` in `CMakeLists.txt`.
- **`ws2812-gpio` SAM support** needs the repo's Zephyr fork (see build section).
- **g1 SERCOM I2C driver:** if the build fails in `i2c_mchp_sercom_g1.c`, the hal_microchip
  checkout is too old.
- **Speaker pins** are taken from the `speaker` example's Explorer mapping (IO 26 = DAC CS,
  IO 12 = SPEAKER ENABLE); if the buzzer stays silent, check these two against your Explorer
  board revision and the `speaker-dac` / `speaker-enable` aliases.
