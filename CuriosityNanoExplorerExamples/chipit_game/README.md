# Explorer Chip It! game

A "Chip It!" reaction game for the Curiosity Nano Explorer. The OLED shows an instruction in large
text, such as **TWIST / IT!**, the same instruction is *announced through the board's buzzer
circuit*, and you have to do that action before the music runs out. The time bar on the OLED and
the white segments on the RGB ring show how much time is left.

## Epilepsy and photosensitivity warning

This game drives the OLED display and the RGB LED ring with rapidly changing, high-contrast
flashes and animations, and couples them to sudden sounds. For some people this kind of
stimulation can trigger seizures or other symptoms of photosensitive epilepsy, including in
people with no previous history of epilepsy.

Before playing - or before letting anyone else play, especially children - note the following:

- If you or a family member has ever had seizures or blackouts triggered by flashing lights,
  consult a doctor before using this project.
- Stop immediately and rest away from the display if you experience dizziness, altered vision,
  eye or muscle twitching, involuntary movements, disorientation, or loss of awareness, and
  consult a doctor.
- Play in a well-lit room and keep some distance from the display; do not play while drowsy.

If you demo, share, or distribute this project, keep this warning with it.

## Sound: the board's own buzzer

Sound comes from the Explorer's on-board buzzer circuit - no wiring, no external buzzer, nothing
to attach:

```
MCP4821 12-bit SPI DAC  ->  PAM8302A class-D amplifier  ->  8 ohm miniature speaker
        (SERCOM1 SPI)              (Explorer IO 26 = DAC CS)      (on board)
```

`SPEAKER ENABLE` (Explorer IO 12) is driven by the firmware through the `speaker-enable` alias.
This is exactly the hardware path of the repo's `speaker` example and section 7.2 ("Audio
feedback") of the Curiosity Nano Explorer user guide. The MCP4821 outputs 12-bit samples where
mid-scale (2048 with `gain-1x`) is silence; clip volume is set in firmware with
`AUDIO_VOLUME_SHIFT` in `src/audio.c` - lower it if the little speaker distorts.

> **Status: written, NOT built, compiled or tested.** No build or hardware run was possible. Expect
> some compile fixes and threshold tuning on real hardware (see "Assumptions" and "Compile risks").

## Instructions and how they are detected

| OLED | Hardware | Detector (baseline captured when the input starts listening) |
|---|---|---|
| CHIP IT! | **the main logo**: touch the capacitive sensor TS4 under the Microchip logo on the Explorer, wired to J404 SENSOR (the `logo_touch` example's pad) | the logo is touched while Chip It! is the target (forgiving: any touch measured between polls completes) |
| COVER IT! | VCNL4200 ambient light @0x51 | light **drops** by at least 50 % and at least 20 counts, 2 samples in a row |
| TOUCH IT! | capacitive pads SW1..SW3 (MCP23008 @0x24, GP5..GP7) | new press on any pad (pads already held at round start must be released first) |
| TWIRL IT! | joystick (MCP23008 GP0..GP3) | up, down, left **and** right each pressed at least once in the round |
| TWIST IT! | potentiometer, ADC AIN7 | change of at least 400 / 4095 in either direction |
| MOVE IT! | VCNL4200 proximity | proximity count **rises** by at least 30 counts or 50 % |
| WARM IT! | MCP9808 @0x1C | temperature **rises** by at least 0.375 °C (+3 s extra time) |
| SAY IT! | microphone, ADC AIN6 on SAM D21 / AIN4 on SAM E51 (branch `microphone`) | peak-to-peak level of a 64-sample window rises by at least 200 counts or 100 %; the mic only listens **after the voice clip is done** (fresh baseline then) |

CHIP IT! - touching the main logo - doubles as the "any input" starter and restarter, and touching
the logo during another instruction is a wrong action. Every instruction has its own voice and
success clip in `audio/` (TWIST IT! and TWIRL IT! included). All thresholds and timings live in
`src/game_config.h`.

## Game options (Kconfig)

| Kconfig | Default | Effect |
|---|---|---|
| `CHIPIT_NO_WRONG_MOVE` | **on** | A wrong action is ignored: the only way to fail a round is the timer ("Too slow!"). Set `CONFIG_CHIPIT_NO_WRONG_MOVE=n` in `prj.conf` to restore the classic toy rule where a wrong action ends the game. |

## How a round sounds

The game drives a sequencer thread in `src/audio.c` through a tiny API (`src/audio.h`):

1. **Boot:** the start prompt (`start.h`) plays over the start screen ("CHIP IT! / Touch or press
   to start").
2. **Any input starts a game:** `audio_game_begin()` cuts whatever is playing and queues
   `drums1.h` (1375 ms). The instant drums1 starts is published as the round's **audio anchor** -
   `game.c` waits for exactly that moment (matched by a monotonic generation counter, so a
   previous round's anchor can never be mistaken for this one) and takes it as the round start.
3. **Slot 1 announces the target:** the instruction's voice clip (`<name>voice.h`, 682 ms) plays
   **once** - and the OLED switches to the instruction at that same instant (the screen keeps the
   previous round or the start screen until then), so you read and hear it together.
4. **Slots 2..N are drum fills** (`drums2.h`, 682 ms each) while you act. The number of slots
   shrinks with the score, so rounds get faster.
5. **Success:** the instruction's success jingle (`<name>success.h`) interrupts the drums within
   ~1 ms, the ring flashes rainbow, and the next round's drums1 follows as soon as the jingle
   finishes.
6. **Failure** (wrong action or out of time): `ending.h` interrupts the drums within ~1 ms, the
   game over screen shows the reason and score, and the start prompt follows - after the 1.5 s
   lockout any input starts a new game.

| Clip | Length | When it plays |
|---|---|---|
| `start.h` | 1175 ms | boot prompt, and after the ending jingle |
| `drums1.h` | 1375 ms | round intro; its first sample is the round anchor |
| `<instruction>voice.h` | 682 ms | slot 1: announces the target, exactly once per round |
| `drums2.h` | 682 ms | every following slot while you act |
| `<instruction>success.h` | 595 ms | on success, interrupts the drums (~1 ms) |
| `ending.h` | 2610 ms | game over, interrupts everything (~1 ms); `start.h` follows |

A round lasts `drums1` plus `ROUND_SLOTS` slots (slot 1 = voice, the rest = drums2 fills):

| Score | ROUND_SLOTS | Round window |
|---|---|---|
| 0-4 | 4 | 4103 ms |
| 5-9 | 3 | 3421 ms |
| 10+ | 2 | 2739 ms |

`extra_time_ms` (Warm it!, Twirl it!) is added after the last full slot, so the deadline can fall
inside a slot; the ending jingle preempts the music cleanly anyway.

## Audio format: 4-bit IMA-ADPCM in internal flash

Every clip lives in the MCU's own internal flash next to the game code - no EEPROM, no SD card,
no second board. The raw PCM set (8 kHz, 8-bit unsigned, ~125 KiB) does not fit next to the game
in the SAMD21G17D's 128 KiB flash, so all clips are **4-bit IMA-ADPCM, 8000 Hz, mono** - about
0.5 bytes per sample, **65,271 bytes = 63.7 KiB for all 20 clips** (16.1 s of audio).

Each header file (`audio/<name>.h`, auto-generated) contains:

- `const uint32_t <name>_samples` - decoded sample count (8 kHz), **identical to the original
  PCM**, so the game timing does not shift;
- `const uint32_t <name>_len` - ADPCM stream length in bytes;
- `const uint8_t <name>_data[<name>_len]` - the ADPCM stream.

Stream layout: a sequence of blocks, each a 4-byte header (int16 little-endian predictor, uint8
step index, uint8 reserved) followed by 256 payload bytes (the last block carries
`ceil(remaining/2)`); 2 samples per byte, low nibble first. `src/audio.c` decodes the blocks on
the fly into the MCP4821 output path; decoding one sample costs a table lookup and a few integer
ops, which is trivial at 8000 samples/s.

| Clip | Samples | Bytes | Length |
|---|---|---|---|
| `drums1.h` | 11000 | 5588 | 1375 ms |
| `start.h` | 9400 | 4776 | 1175 ms |
| `ending.h` | 20878 | 10603 | 2610 ms |
| `drums2.h` | 5454 | 2771 | 682 ms |
| 8× `<instruction>voice.h` (chipit, coverit, moveit, sayit, touchit, twirlit, twistit, warmit) | 5454 each | 2771 each | 682 ms each |
| 8× `<instruction>success.h` | 4758-4779 | 2419-2430 | 595-597 ms each |
| **Total (20 clips)** | **128452** | **65271 = 63.7 KiB** | **16.06 s** |

Re-encode or regenerate clips with the encoder script (in `tools/`):

```
python tools/adpcm_encode.py myclip.wav > audio/myclipvoice.h   # from a WAV file
python tools/adpcm_encode.py audio/old_clip.h > audio/old_clip.h # legacy 8-bit PCM header
```

It accepts 8/16/32-bit WAV files or the legacy 8-bit unsigned PCM headers, resamples to 8 kHz
mono, and emits a header with the exact sample count of the source. The encoder is Python-only,
needs no third-party packages, and is the authoritative tool for the `audio/` set.

**Pacing note (chipmunk fix):** samples are paced against absolute system-tick targets. If an
interrupt-blocked stretch (the WS2812B ring bit-banging, an OLED refresh) makes playback fall
behind by more than ~2 ms, `pace_sample()` re-anchors the playhead to the current tick instead of
free-running to catch up - rushing the catch-up is what made long clips play "fast forward"
(high-pitched "chipmunk mode"). With the re-anchor, every sample is still emitted at the exact
8 kHz spacing; a stall only shifts the remaining audio slightly later, and never accumulates
across clips.

## The interrupt engine (why the jingles always cut in)

- **Sample-level abort:** preemption requests are checked for every 125 us sample, so a
  success/failure jingle starts within about 1 ms - not at the end of an ADPCM block or clip.
  On a cut the DAC is parked at mid-scale (silence) immediately.
- **No lost commands:** the game threads hand the sequencer commands over a message queue
  guarded by monotonic generation counters. A preemption can never be "cleared" by the sequencer
  before the command lands (the race that made interrupts randomly fail in earlier revisions),
  and a full queue returns an error instead of silently dropping the request.
- **Audio-anchored timing:** every round's drums1 start publishes `(generation, timestamp)`;
  `game.c` waits for its own generation and uses the timestamp as the round start, so deadlines
  land exactly on music boundaries even when a success jingle delays the next round.

## Board setup and wiring

**Audio/buzzer: nothing to wire.** The MCP4821 DAC, the PAM8302A amplifier and the speaker are on
the Explorer; `SPEAKER ENABLE` (Explorer IO 12) is firmware-driven.

**Chip It! - the main logo touch button** (from the `logo_touch` example; the sensor must sit on a
PTC Y line):

| Board | MCU pin / PTC line | Explorer socket | Wiring |
|---|---|---|---|
| SAM D21 Curiosity Nano | PA02, Y0 | ADC0 | wire ADC0 to the SENSOR pin at J404, and REMOVE the pin jumper connecting ADC0 and SW1 |
| SAM E51 Curiosity Nano | PA03, Y0 | IO 36 (DAC LDAC) | wire IO 36 to the SENSOR pin at J404, and REMOVE the pin jumper connecting IO 36 and DAC LDAC |

On the SAM E51 the freed DAC LDAC position must then be jumpered to **GND**, so the MCP4821
latches its output register on every chip select edge: PA03 now belongs to the touch pad, so
unlike the `speaker` example the DAC node has no `ldac-gpios`. If the buzzer produces only one
stuck or garbled sample per clip, check this jumper first. On the SAM D21, LDAC is not routed to
a Nano pin at all, so the DAC latches on CS; PA02 is the touch pad, so the SoC's own `&dac0` is
disabled.

Leave the J404 SHIELD pin unconnected and do not fit a jumper cap across J404. The jumper wire is
part of the sensor, so touching it also registers as a touch; keep it short and away from your
hand.

## Supported boards and build

| Board | `-b` | PyOCD pack |
|---|---|---|
| SAM D21 Curiosity Nano | `samd21_cnano` | atsamd21g17d |
| SAM E51 Curiosity Nano | `same51_cnano` | atsame51j20a |

Both boards build the exact same way, use the same full clip set from their own internal flash
and need no per-board audio code. Use the repo's Zephyr fork (`capstone/demo`, see the top-level
repo README). It contains the board files and the SAM support for `ws2812-gpio`. Then:

```
west build -p always -b samd21_cnano CuriosityNanoExplorerExamples/chipit_game
west flash
```

(`-b same51_cnano` for the SAM E51.)

## Code layout

```
CMakeLists.txt  prj.conf  README.md
boards/samd21_cnano.overlay  boards/samd21_cnano.conf
boards/same51_cnano.overlay  boards/same51_cnano.conf
audio/*.h           the 20 clips: 8 kHz mono, 4-bit IMA-ADPCM headers (see "Audio format")
dts/bindings/       microchip,mcp4821.yaml (out-of-tree DAC binding, speaker example)
tools/adpcm_encode.py  the clip encoder (WAV or legacy PCM header -> ADPCM header)
src/main.c          init + main loop (20 ms poll)
src/game.c/.h       state machine, timed by the audio anchor
src/game_config.h   all tunables, incl. the audio-anchored round window
src/ui.c/.h         OLED screens (CFB, picks the largest font that fits)
src/ring.c/.h       WS2812 animations (rainbow flash, countdown, fail, idle)
src/audio.c/.h      sequencer thread: ADPCM decode + playlist + sample-level preemption
src/dac_mcp4821.c   MCP4821 DAC driver (from the speaker example)
src/hw/             one owner module per chip: ioexp.c (MCP23008), vcnl4200.c, analog.c (ADC)
src/inputs/         input.h (common interface, incl. INPUT_CHIP), detector.c (baseline/threshold
                    helper), inputs.c (registry), input_<name>.c (one per instruction)
src/touch/          touch_backend.h + per-board logo-touch backend:
                    freetouch_backend.c + freetouch/ (SAM D21, Adafruit FreeTouch)
                    qtouch/ (SAM E51, Microchip QTouch - see qtouch/README.md)
                    touch_backend_stub.c (other boards: CHIP IT! reports unavailable)
```

### Adding an input
1. Write `src/inputs/input_foo.c` that defines a `const struct chipit_input input_foo` with
   `verb`, `init`, `arm` (capture the baseline), `poll` (returns `INPUT_IDLE`, `INPUT_ACTIVITY` or
   `INPUT_COMPLETE`), plus optional `extra_time_ms`, `ignore_mask` and `can_fail`.
2. Add `INPUT_FOO` to `enum chipit_input_id` and the `extern` in `input.h`.
3. Add it to the registry in `inputs.c` and to `CMakeLists.txt`.
4. Optional: convert `<name>voice.h` / `<name>success.h` clips with `tools/adpcm_encode.py`
   (8 kHz mono WAV or legacy PCM header), drop them into `audio/` and reference them in the
   `voice_clips[]` / `success_clips[]` tables in `audio.c`; without clips the drums play instead.

`INPUT_ACTIVITY` is for multi-step actions. For example, one joystick direction counts as "any
input" on the start screen and as a wrong action in other rounds, but it does not complete
"Twirl it!".

Inputs that fail `init()` (for example, a sensor that doesn't respond) are left out of the random
selection. The start screen then says "Some sensors off", and the console prints which ones. On a
board without a logo-touch backend (`touch_backend_stub.c`), CHIP IT! drops out the same way.

## Flash budget (128 KiB flash / 16 KiB SRAM on the SAMD21)

The SAMD21G17D has **128 KiB flash and 16 KiB SRAM**; the SAME51J20A has 1 MiB / 256 KiB.

- **Flash:** the 20 ADPCM clips take **63.7 KiB** of rodata - about half of the original
  8-bit PCM set (~125 KiB), which is what forced a "slim clip set" on the SAMD21 in earlier
  revisions. By the earlier revision's own link accounting (kernel + OLED/CFB + touch backend +
  game logic ~ 57 KiB on this app), 57 KiB + 63.7 KiB = ~121 KiB fits the SAMD21's 128 KiB with
  **roughly 7 KiB of headroom**, so **both boards link the identical full clip set** - no
  compile-time trim, no `CHIPIT_ALL_CLIPS` switch. Headroom is tight: if your tree links bigger
  (different Zephyr version, extra logging), trim clips or logging as below. If a future clip set grows: drop per-instruction clips from
  `voice_clips[]` / `success_clips[]` in `audio.c` (a `NULL` entry plays a drums2 fill instead;
  each pair frees ~5.1 KiB), or set `CONFIG_LOG=n` in `prj.conf` for a few more KiB.
- **SRAM:** the 1 KiB CFB frame buffer comes from the 4096-byte heap (`prj.conf`), the audio
  sequencer thread uses a 2048-byte stack plus a few dozen bytes of decoder state (the ADPCM
  stream is read in place from flash - no block buffer), and `main` runs on a 2048-byte stack
  (`CONFIG_MAIN_STACK_SIZE=2048`) - comfortably inside 16 KiB.

## The SAM E51's shared ADC0 (QTouch + potentiometer + microphone)

The SAM E51's Peripheral Touch Controller is part of ADC0, and the logo_touch example simply
disables ADC0 for Zephyr. This game cannot: the potentiometer and microphone need it. ADC0 is
therefore kept enabled (its generic clock moved to the 8 MHz GCLK3 the QTouch configuration was
generated for), and access is serialized in `src/touch/qtouch/qtouch_backend.c`:

- Touch measurements run **on demand** from the game thread (`touch_backend_read()`), not from a
  background thread: the backend triggers `touch_timer_handler()`, pumps `touch_process()` until
  the measurement completes (with a timeout), then hands the reading to `input_chip.c`.
- The ADC0 `RESRDY` interrupt is shared by re-pointing its handler: outside a measurement
  window it belongs to the Zephyr ADC driver (whose synchronous `adc_read()` completes
  through it); inside a window `qtouch_measure_cycle()` installs the QTouch library's
  handler with `irq_connect_dynamic()` and hands the line back afterwards. That is why
  `CONFIG_DYNAMIC_INTERRUPTS=y` is set in `boards/same51_cnano.conf`: a second static
  `IRQ_CONNECT()` on the same line would be rejected at build time by `gen_isr_tables.py`.
  The pot and microphone reads of `analog.c` run between measurement windows.
- Both sides run on the game thread, so the sharing is safe by construction. Expect a slightly
  longer poll tick whenever a touch measurement is taken.

Note the channels: on the SAM E51 the Explorer's microphone is on ADC0 **AIN4**, not AIN6
as on the SAM D21 (the updated `microphone` example reads `channel@4`). The SAME51
overlay therefore defines `channel@7` (potentiometer) and `channel@4` (microphone), and
`zephyr,user` points the `microphone` io-channel at `<&adc0 4>`.

## Merged overlays: per-board resources

| Function | SAM D21 | SAM E51 | Source example |
|---|---|---|---|
| Explorer I2C (OLED, MCP23008, VCNL4200, MCP9808) | SERCOM4 PA12/PA13 | SERCOM2 PA12/PA13 | ambient_light, joystick_oled, proximity_sensor, temperature_sensor, capacitive_touch |
| Potentiometer | `&adc` AIN7 (PA07), REF_INTERNAL | `&adc0` AIN7, REF_INTERNAL | potentiometer_reading |
| Microphone | `&adc` AIN6 (PA06), REF_VDD_1_2 | `&adc0` AIN4, REF_VDD_1 | microphone (branch) |
| RGB ring (8x WS2812B) | PA28, ws2812-gpio | PB04, ws2812-gpio | rgb_ring |
| Chip It! (main logo touch) | PA02 (PTC Y0) via ADC0 socket | PA03 (PTC Y0) via IO 36 | logo_touch |
| Buzzer DAC (active) | SERCOM1 SPI PA16/17/19, CS PA27 (IO 26), EN PB02 (IO 12) | SERCOM1 SPI, CS PB05 (IO 26), EN PB14 (IO 12), LDAC->GND jumper | speaker |
| Console | SERCOM5 | SERCOM5 | board default |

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
   *Assumption:* the SAME51 board uses a driver with the same per-call setup behaviour. If it
   uses the Microchip g1 ADC driver, check this.
4. **OLED compatible.** The examples use both `solomon,ssd1306b` (majority) and `solomon,ssd1306`.
   The game uses `ssd1306b`. If your tree rejects it, switch to the other one.
5. **joystick_oled restated SERCOM4/SERCOM2** (pinctrl with `input-enable`, clocks). The game
   relies on the board defaults, like the other 6 examples. If I2C reads fail on SAME51, copy the
   `input-enable` pinctrl block from `joystick_oled`.
6. **Heap:** the examples used 2048 to 8192 bytes. The game uses 4096 (the 1 KiB CFB frame buffer
   plus margin) in `prj.conf` and 8192 on SAME51 via `same51_cnano.conf`.
7. **MCP9808 sign bit:** the `temperature_sensor` example tests bit 5. According to the
   datasheet, the sign is bit 4, which `input_warm.c` uses.
8. **PA02/PA03 vs. the DACs.** On the D21, PA02 is the SoC DAC output *and* the logo touch pad,
   so `&dac0` is disabled (as in logo_touch) and sound comes from the on-board MCP4821 on
   SERCOM1 - no pin overlap with I2C, ADC or ring. On the E51, PA03 is the MCP4821's LDAC *and*
   the logo touch pad; the DAC node omits `ldac-gpios` and the LDAC position is jumpered to GND
   (see wiring).
9. **QTouch vs. the Zephyr ADC driver on the E51** - see the ADC0 section above.
10. **Audio pacing.** The `speaker` example paced samples with `k_busy_wait()` (a busy loop with
    a flat pitch). The game paces the 8 kHz stream against the 32768 Hz system tick with a
    fractional accumulator instead: exact average rate, steady pitch, and the CPU sleeps between
    samples (`CONFIG_SYS_CLOCK_TICKS_PER_SEC=32768` in `prj.conf`). The ADPCM decode between
    samples is a few integer ops and does not audibly load the 48 MHz Cortex-M0+.

## Assumptions (where the repo is ambiguous)

- **Touch pads:** the "capacitive touch" pads are SW1..SW3 on MCP23008 GP7..GP5, as in both the
  capacitive_touch and joystick_oled examples.
- **Chip It! press detection is forgiving:** any touch of the main logo while it is polled
  completes the round, even one already held at arm time. Strict edge-only detection would trade
  missed taps for held-press auto-completions; change `input_chip.c` if you want the opposite
  trade-off.
- **"Wrong action" policy** (all of it is in each input's descriptor):
  - **Chip it!** (`can_fail = true`): a logo touch during another instruction is a wrong action.
  - **Move it!** (`can_fail = false`): hands reaching for the board pass the proximity sensor.
  - **Say it!** (`can_fail = false`): the mic picks up joystick clicks and board taps. It only
    starts listening once the voice clip has finished - a fresh baseline is captured then, so the
    announcement itself can never count as the shout.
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
- **Buzzer pins** are taken from the `speaker` example's Explorer mapping (IO 26 = DAC CS,
  IO 12 = SPEAKER ENABLE); if the buzzer stays silent, check these two against your Explorer
  board revision and the `speaker-dac` / `speaker-enable` aliases - and confirm the speaker
  enable pin is actually being driven high (console logs it at init).

## E51 fixes in this patch set (Zephyr 4.5)

1. **IRQ 119 build error** (`multiple registrations at table_index 119`): Zephyr 4.5's
   `samd5x.dtsi` gives ADC0 two named interrupts (`overrun` = 118, `resrdy` = 119) and the
   `adc_sam0` driver registers its ISR on `resrdy` (its synchronous `adc_read()` completes
   through it). The touch backend therefore re-points that handler per measurement window
   with `irq_connect_dynamic()` (`CONFIG_DYNAMIC_INTERRUPTS=y` in
   `boards/same51_cnano.conf`) instead of adding a second static `IRQ_CONNECT()`.
2. **Frozen start screen, dead inputs**: `qtouch_measure_cycle()` used to leave ADC0
   *disabled* after every touch window. The `adc_sam0` driver only sets `CTRLA.ENABLE` once
   at init and never re-enables a disabled ADC, and `analog.c`'s channel cache skipped
   re-setup for the pot - so the first potentiometer read after the first touch window
   started a conversion on a disabled ADC and blocked the game thread forever (TOUCH is
   polled before TWIST). The window now leaves ADC0 enabled and idle, re-arms
   `INTENSET.RESRDY`, hands the line back to the driver, and calls the new
   `analog_force_reconfig()` (in `src/hw/analog.c`, declared in `src/hw/hw.h`) so the next
   pot/mic read re-runs `adc_channel_setup_dt()` - the window leaves its own
   mux/reference/prescaler in the ADC. `qtouch_init_adc()` also clears ENABLE before its
   SWRST (enable-protected writes are discarded while the core is running).
3. **Microphone channel**: AIN6 (SAM D21) -> AIN4 (SAM E51), matching the updated
   `microphone` example.
4. **Audio sanity**: the MCP4821 SPI clock is already 1 MHz in `boards/same51_cnano.overlay`
   (10 kHz could not carry an 8 kHz stream). The audio sequencer thread runs independently
   of the game loop, so the start-screen freeze never explains silence by itself.

### If the build works but there is still no sound

Watch the boot console: `audio.c` reports problems there (`LOG_WRN`), e.g. "DAC ... not
ready" or "SPEAKER_ENABLE configure failed". A clean boot console with no sound means the
wiring: the IO 36 <-> DAC LDAC jumper must be REMOVED and the freed DAC LDAC position
jumpered to **GND** (without it the MCP4821 never latches a new sample), and SPEAKER ENABLE
is Explorer IO 12 (PB14), driven high at init. If the boot console prints
"init done - entering game loop" but the screen never responds, re-post the console log.
