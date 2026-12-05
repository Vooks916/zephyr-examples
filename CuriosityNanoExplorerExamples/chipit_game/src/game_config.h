/* SPDX-License-Identifier: Apache-2.0 */
/* All game tunables in one place. Thresholds are untested guesses - tune on hardware. */
#ifndef CHIPIT_GAME_CONFIG_H_
#define CHIPIT_GAME_CONFIG_H_

/*
 * Round timing is anchored to the audio sequencer (src/audio.c). A round
 * starts when its drums1 clip starts (the audio anchor in audio.h) and must
 * be completed before the end of the last voice/drums2 slot, so deadlines
 * always land on a slot boundary:
 *
 *   | drums1 1375 ms | slot 1: voice 682 ms | slot 2: drums2 | ... |
 *   ^ anchor (round starts)                        ^ deadline
 *
 * Slot 1 announces the instruction, the remaining slots are drums2 fills.
 * ROUND_SLOTS shrinks from 4 (4103 ms) via 3 (3421 ms) to 2 (2739 ms) as the
 * score grows. An input's extra_time_ms (Warm it!, Twirl it!) is added after
 * the last full slot and can push the deadline into a slot; the game over
 * jingle preempts the music cleanly anyway.
 */
#define AUDIO_DRUMS1_MS        1375U   /* length of the drums1.h clip */
#define AUDIO_SLOT_MS           682U   /* length of a voice or drums2 clip */
#define ROUND_SLOTS_START         4U   /* slots after drums1 at score 0 */
#define ROUND_SLOTS_SHRINK_EVERY  5U   /* one slot less per 5 points */
#define ROUND_SLOTS_MIN           2U   /* floor (voice + 1 drum fill) */

#define ROUND_SETTLE_MS          250U   /* inputs ignored right after arming */
#define GAME_OVER_LOCKOUT_MS    1500U   /* before "any input" restarts */
#define POLL_PERIOD_MS            20U
#define OLED_BAR_REFRESH_MS      200U

/* Cover it! - VCNL4200 ambient light must DROP by >= 50 % (and >= 20 counts) */
#define COVER_ABS_COUNTS          20
#define COVER_PCT                 50
/* Move it! - VCNL4200 proximity count must RISE by >= 30 counts or 50 % */
#define MOVE_ABS_COUNTS           30
#define MOVE_PCT                  50
/* Twist it! - potentiometer change of ~10 % of the 12-bit range */
#define TWIST_ABS_COUNTS         400
/* Warm it! - MCP9808 rise in 1/16 degC (6 = 0.375 degC) */
#define WARM_ABS_SIXTEENTHS        6
#define WARM_EXTRA_TIME_MS      3000U
/* Say it! - microphone peak-to-peak level rise (64-sample window) */
#define SAY_ABS_COUNTS           200
#define SAY_PCT                  100
#define SAY_WINDOW_SAMPLES        64U
/* Twirl it! - all four joystick directions */
#define TWIRL_EXTRA_TIME_MS     1500U

/* RGB ring */
#define RING_BRIGHTNESS           32U

#endif
