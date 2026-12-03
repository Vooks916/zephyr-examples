/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Audio for the Bop It! game, played through the Explorer's on-board sounder
 * ("buzzer"): MCP4821 SPI DAC -> Class-D amplifier -> 8 ohm speaker
 * (Curiosity Nano Explorer user guide 7.2). No wiring needed; the board's
 * SPEAKER ENABLE line (IO 12) is driven by src/audio.c.
 *
 * A sequencer thread (see audio.c) streams the 8 kHz / 8-bit unsigned PCM
 * clips from audio/*.h. The game drives it through this small API:
 *
 *   boot / after a loss    start.h prompt (start.h follows ending.h)
 *   new game / next round  audio_game_begin(): drums1, then alternating
 *                          voice ("... it!") and drums2 slots forever
 *   success                the instruction's success clip, preempting
 *                          whatever is playing; the playlist then holds
 *                          until the next audio_game_begin()
 *   failure                ending.h, preempting whatever is playing,
 *                          followed by the start.h prompt (on the slim
 *                          clip set, BOPIT_ALL_CLIPS == 0 in audio.c, the
 *                          ending jingle is compiled out and the prompt
 *                          follows the drums directly)
 *
 * Round alignment: voice and drums2 slots are AUDIO_SLOT_MS long (682 ms,
 * the length of every voice/drums2 clip) and drums1 is AUDIO_DRUMS1_MS
 * (1375 ms). Every audio_game_begin() restarts the playlist at drums1 and
 * is published as the "round anchor" below; game.c waits for the anchor and
 * starts each round's timer there, so round deadlines always fall exactly
 * on a slot boundary.
 */
#ifndef BOPIT_AUDIO_H_
#define BOPIT_AUDIO_H_

#include <stdint.h>

#include "input.h"

int audio_init(void);

/* Idle prompt: play start.h once, preempting the current audio. */
void audio_play_start(void);

/* Voice clip announced by the NEXT voice slot of the game playlist. */
void audio_set_instruction(enum bopit_input_id id);

/* (Re)start the game playlist from drums1. If a one-shot (success jingle)
 * is still playing, the restart happens as soon as it finishes. */
void audio_game_begin(void);

/* Play the success clip of an instruction, preempting the current audio
 * (TWIST/TWIRL - and WARM/SAY on the slim clip set - have no success clip;
 * drums2 is played as a fill instead). The game playlist then holds until
 * the next audio_game_begin(). */
void audio_play_success(enum bopit_input_id id);

/* Leave game mode: play ending.h followed by the start.h prompt,
 * preempting the current audio. */
void audio_game_over(void);

/* Round anchor: a counter incremented every time drums1 starts, and the
 * k_uptime millisecond timestamp of that moment. game.c waits for the
 * counter to change, then takes the timestamp as the round start. */
uint32_t audio_anchor_generation(void);
int64_t audio_anchor_time(void);

#endif /* BOPIT_AUDIO_H_ */
