/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Chip It! state machine (single thread, polled every POLL_PERIOD_MS), now
 * driven by the audio sequencer (src/audio.c):
 *
 *   START --any input--> new game: drums1 plays, the voice slot announces
 *   the target ONCE, then drums2 fills the remaining slots forever
 *
 *   ROUND --target COMPLETE--> success clip, then the next round (drums1)
 *         |--wrong input / deadline--> ending.h + start.h prompt
 *
 * With CONFIG_CHIPIT_NO_WRONG_MOVE (default y) the wrong-input exit is
 * compiled out: the deadline is the only way to lose a round.
 *
 * A round is timed from its "audio anchor" - the moment its drums1 clip
 * starts (see audio.h) - not from when start_round() runs: the sequencer
 * first has to finish the success jingle of the previous round (or the
 * start prompt). Until the anchor fires, the round is not timed and input
 * activity is ignored; the instruction has not been announced yet.
 *
 * The instruction goes on the OLED exactly when its voice clip starts
 * (AUDIO_DRUMS1_MS after the anchor), so the screen and the audio announce
 * it together. A Say It! round does not listen until the voice clip is
 * over: the mic must not hear the announcement itself.
 */
#include <zephyr/kernel.h>
#include <zephyr/random/random.h>
#include <zephyr/sys/printk.h>
#include "game.h"
#include "game_config.h"
#include "inputs.h"
#include "ui.h"
#include "ring.h"
#include "audio.h"

enum game_state { STATE_START, STATE_ROUND, STATE_GAME_OVER };

static enum game_state state;
static enum chipit_input_id target;
static int prev_target = -1;
static uint32_t score, best;
static int64_t round_start, round_deadline, armed_at, next_redraw;
static bool waiting_anchor;
static uint32_t anchor_gen;
static uint32_t rng_mix;
static bool instruction_shown; /* OLED instruction drawn (at the voice)? */
static bool say_listening;     /* Say it!: mic listens only after the voice */

/* Voice/drums2 slots after drums1 shrink as the score grows. */
static uint32_t round_slots(void)
{
	uint32_t slots = ROUND_SLOTS_START - score / ROUND_SLOTS_SHRINK_EVERY;

	return MAX(slots, ROUND_SLOTS_MIN);
}

/* Round time from the audio anchor: drums1 + the slots, plus any extra time
 * the input asks for (Warm it!, Twirl it!). The extra time is added after
 * the last full slot, so the deadline can fall inside a slot; the game over
 * jingle preempts the music cleanly anyway. */
static uint32_t round_time_ms(void)
{
	return AUDIO_DRUMS1_MS + round_slots() * AUDIO_SLOT_MS +
	       inputs_get(target)->extra_time_ms;
}

static enum chipit_input_id pick_target(void)
{
	uint32_t avail = inputs_available();
	uint32_t n = 0;
	enum chipit_input_id ids[INPUT_COUNT];

	for (int i = 0; i < INPUT_COUNT; i++) {
		/* avoid the same instruction twice in a row when possible */
		if ((avail & BIT(i)) && (i != prev_target || __builtin_popcount(avail) == 1)) {
			ids[n++] = (enum chipit_input_id)i;
		}
	}
	return ids[(sys_rand32_get() ^ rng_mix) % n];
}

/* Any activity on any input (used to start / restart). */
static bool any_activity(const enum input_state st[INPUT_COUNT])
{
	for (int i = 0; i < INPUT_COUNT; i++) {
		if (st[i] != INPUT_IDLE) {
			return true;
		}
	}
	return false;
}

static void arm(void)
{
	inputs_arm_all();
	armed_at = k_uptime_get();
}

static uint32_t permille_left(int64_t now)
{
	int64_t total = round_deadline - round_start;
	int64_t left = round_deadline - now;

	return (left <= 0 || total <= 0) ? 0U : (uint32_t)((left * 1000) / total);
}

static void start_round(void)
{
	target = pick_target();
	prev_target = target;
	/* (Re)start the playlist at drums1 with this instruction's voice
	 * clip. audio_game_begin() hands back THIS round's generation; the
	 * sequencer publishes it as the anchor when this round's drums1
	 * actually starts (it first lets a success jingle finish), so there
	 * is no stale-anchor race: an earlier round's anchor carries a
	 * smaller generation and is never mistaken for ours. */
	anchor_gen = audio_game_begin(target);
	waiting_anchor = true;
	next_redraw = 0;
	instruction_shown = false;
	/* Not drawn here: the OLED shows the instruction exactly when its
	 * voice clip starts, AUDIO_DRUMS1_MS after this round's drums1
	 * (see game_step). Until then the screen keeps the previous round
	 * (whose success jingle is playing) or the start screen. */
	printk("Round %u: %s IT! (%u ms)\n", score + 1,
	       inputs_get(target)->verb, round_time_ms());
}

static void anchor_round(void)
{
	/* drums1 just started: this is the round anchor. */
	round_start = audio_anchor_time();
	round_deadline = round_start + round_time_ms();
	waiting_anchor = false;
	/* Say it! stays deaf until its voice clip is over (game_step);
	 * every other input listens from the anchor on. */
	say_listening = (target != INPUT_SAY);
	arm();
	next_redraw = 0;
}

static void new_game(void)
{
	rng_mix ^= k_cycle_get_32(); /* player timing adds entropy */
	score = 0;
	prev_target = -1;
	state = STATE_ROUND;
	start_round();
}

static void game_over(const char *reason)
{
	printk("Game over (%s), score %u\n", reason, score);
	best = MAX(best, score);
	audio_game_over(); /* ending.h, then the start.h prompt (preempts) */
	ui_show_game_over(score, best, reason);
	ring_fail();
	k_msleep(GAME_OVER_LOCKOUT_MS);
	arm();
	state = STATE_GAME_OVER;
}

void game_init(uint32_t missing_inputs)
{
	state = STATE_START;
	ui_show_start(missing_inputs);
	arm();
	audio_play_start(); /* idle prompt: start.h */
}

void game_step(void)
{
	enum input_state st[INPUT_COUNT];
	int64_t now = k_uptime_get();

	inputs_poll_all(st);
	if (now - armed_at < ROUND_SETTLE_MS) {
		return; /* let sensors settle after the baseline was captured */
	}

	switch (state) {
	case STATE_START:
	case STATE_GAME_OVER:
		ring_idle_step();
		if (any_activity(st)) {
			new_game();
		}
		break;

	case STATE_ROUND: {
		const struct chipit_input *t = inputs_get(target);

		if (waiting_anchor) {
			/* Waiting for THIS round's drums1 to start: the
			 * anchor generation must have reached the one
			 * audio_game_begin() gave us. */
			if (audio_anchor_generation() >= anchor_gen) {
				anchor_round();
			}
			break;
		}
		if (!say_listening &&
		    now >= round_start + AUDIO_DRUMS1_MS + AUDIO_SLOT_MS) {
			/* The voice clip just finished: capture a fresh
			 * ambient baseline and start listening. Whatever
			 * the mic picked up against the old baseline (the
			 * announcement itself) is discarded with it. */
			say_listening = true;
			inputs_arm_one(INPUT_SAY);
			st[INPUT_SAY] = INPUT_IDLE;
		}
		if (st[target] == INPUT_COMPLETE && say_listening) {
			score++;
			audio_play_success(target);
			ring_rainbow_flash();
			start_round();
			break;
		}
		/* CONFIG_CHIPIT_NO_WRONG_MOVE defaults to y (see Kconfig):
		 * with it set, a wrong action is simply ignored and only
		 * the deadline can end the round. */
		if (!IS_ENABLED(CONFIG_CHIPIT_NO_WRONG_MOVE)) {
			for (int i = 0; i < INPUT_COUNT; i++) {
				if (i != (int)target && st[i] != INPUT_IDLE &&
				    inputs_get(i)->can_fail &&
				    !(t->ignore_mask & BIT(i))) {
					game_over("Wrong move!");
					return;
				}
			}
		}
		if (now >= round_deadline) {
			game_over("Too slow!");
			break;
		}
		if (!instruction_shown && now < round_start + AUDIO_DRUMS1_MS) {
			break; /* drums1 still playing: OLED keeps the old screen */
		}
		if (!instruction_shown || now >= next_redraw) {
			/* First draw lands exactly on the voice clip start
			 * (AUDIO_DRUMS1_MS after the anchor), so the OLED and
			 * the audio announce together; afterwards the screen
			 * and the ring refresh every OLED_BAR_REFRESH_MS. The
			 * bar shows the true remaining fraction of the round
			 * (the deadline still includes drums1). */
			uint32_t left = permille_left(now);

			instruction_shown = true;
			ui_show_instruction(t->verb, score, left);
			ring_countdown(left);
			next_redraw = now + OLED_BAR_REFRESH_MS;
		}
		break;
	}
	}
}
