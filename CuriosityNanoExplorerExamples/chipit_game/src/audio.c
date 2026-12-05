/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Audio sequencer for the Chip It! game - see audio.h for the API contract.
 *
 * Output path - the board's "buzzer" (Explorer user guide 7.2): the
 * on-board MCP4821 SPI DAC feeds the PAM8302A Class-D amplifier, which
 * drives the 8 ohm miniature speaker. That is the same hardware the
 * `speaker` example drives, so no wiring is needed; SPEAKER ENABLE (IO 12)
 * is driven here through the speaker-enable alias. Decoded samples go out at
 * 8 kHz through src/dac_mcp4821.c, mid-scale = silence.
 *
 * Clips: everything in audio/ is 4-bit IMA-ADPCM, 8000 Hz mono, generated
 * by tools/adpcm_encode.py (~64 KiB for all 20 clips, so the whole set
 * fits next to the game even in the SAMD21's 128 KiB flash). The stream is
 * decoded block by block while it is played - decode cost is a table
 * lookup plus a few ALU ops per sample, far below the 125 us sample
 * budget. The preemption check below runs at SAMPLE granularity, so a
 * success/failure jingle cuts the drums within about a millisecond, never
 * at a block boundary.
 *
 * Pacing: the system tick is used as a fractional accumulator, so the
 * average rate is exactly 8 kHz whatever CONFIG_SYS_CLOCK_TICKS_PER_SEC is
 * (prj.conf sets 32768, whose 30.5 us tick keeps the per-sample jitter to
 * one tick). This replaces the k_busy_wait() pacing of the speaker
 * example, which played slightly flat.
 *
 * Sequence: the thread owns a tiny command queue and the game playlist:
 *
 *   drums1 (round anchor) -> the instruction's voice clip ONCE
 *   -> alternating drums1/drums2 fills -> ... until the player
 *   succeeds or fails. Success/failure one-shots PREEMPT whatever is
 *   playing.
 *
 * Preemption uses a monotonic generation counter that is never cleared:
 * a submit bumps the counter, then enqueues; play_clip() snapshots the
 * counter and aborts when it changes, then the sequencer blocks until the
 * preempting command shows up in the queue. The previous scheme used a
 * clearable flag set before the put and cleared right after the queue
 * drain - if the command landed after the clear, the interrupt was lost
 * until the clip finished (interrupts "not interrupting", commands
 * dropped). With the counter there is no window in which a request can be
 * missed.
 *
 * The timeline runs even if the DAC is missing (build for a board without
 * the speaker nodes), so game timing is identical with or without sound.
 */
#include <zephyr/devicetree.h>
#include <zephyr/device.h>
#include <zephyr/drivers/dac.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/util.h>

#include <stdint.h>

#include "audio.h"

LOG_MODULE_REGISTER(chipit_audio, CONFIG_LOG_DEFAULT_LEVEL);

/*
 * The complete clip set. Every clip is 4-bit IMA-ADPCM, 8 kHz mono, with
 * the same sample count as the original PCM (so the round timing is
 * unchanged); see tools/adpcm_encode.py and the README "Audio format"
 * section. All 20 clips total ~64 KiB and fit on every supported board -
 * including the SAMD21's 128 KiB - so nothing is compiled out anymore.
 */
#include "chipitsuccess.h"
#include "chipitvoice.h"
#include "coveritsuccess.h"
#include "coveritvoice.h"
#include "drums1.h"
#include "drums2.h"
#include "ending.h"
#include "moveitsuccess.h"
#include "moveitvoice.h"
#include "sayitsuccess.h"
#include "sayitvoice.h"
#include "start.h"
#include "touchitsuccess.h"
#include "touchitvoice.h"
#include "twirlitsuccess.h"
#include "twirlitvoice.h"
#include "twistitsuccess.h"
#include "twistitvoice.h"
#include "warmitsuccess.h"
#include "warmitvoice.h"

#define AUDIO_SAMPLE_RATE 8000U

/* ADPCM block layout (tools/adpcm_encode.py): 4-byte header, then 256
 * payload bytes (the last block: only the remainder), 2 samples per byte,
 * low nibble first. */
#define ADPCM_BLOCK_BYTES 256U

/*
 * Output scaling. A decoded sample is signed 16-bit; the MCP4821 runs at
 * 12 bits (2048 = silence with gain-1x). AUDIO_VOLUME_SHIFT bits are
 * shifted off the bottom: 4 = full scale, 5 = -6 dB, ... lower it if the
 * little speaker distorts.
 */
#define AUDIO_VOLUME_SHIFT 4U
#define AUDIO_SILENCE 2048U
#define AUDIO_FULL_SCALE 4095U

struct audio_clip {
	const uint8_t *data;   /* ADPCM stream */
	uint32_t len;          /* stream bytes */
	uint32_t samples;      /* decoded samples - exact clip length */
};

#define CLIP(name)                                                                                 \
	{                                                                                          \
		name##_data, (uint32_t)name##_len, (uint32_t)name##_samples                        \
	}

static const struct audio_clip clip_drums1 = CLIP(drums1);
static const struct audio_clip clip_drums2 = CLIP(drums2);
static const struct audio_clip clip_start = CLIP(start);
static const struct audio_clip clip_ending = CLIP(ending);

/* Every instruction has its own voice and success clip (8000 Hz IMA-ADPCM
 * headers in audio/); NULL is still valid and falls back to a drums2 fill. */
static const struct audio_clip *const voice_clips[INPUT_COUNT] = {
	[INPUT_COVER] = &(const struct audio_clip)CLIP(coveritvoice),
	[INPUT_TOUCH] = &(const struct audio_clip)CLIP(touchitvoice),
	[INPUT_TWIRL] = &(const struct audio_clip)CLIP(twirlitvoice),
	[INPUT_TWIST] = &(const struct audio_clip)CLIP(twistitvoice),
	[INPUT_MOVE] = &(const struct audio_clip)CLIP(moveitvoice),
	[INPUT_WARM] = &(const struct audio_clip)CLIP(warmitvoice),
	[INPUT_SAY] = &(const struct audio_clip)CLIP(sayitvoice),
	[INPUT_CHIP] = &(const struct audio_clip)CLIP(chipitvoice),
};

static const struct audio_clip *const success_clips[INPUT_COUNT] = {
	[INPUT_COVER] = &(const struct audio_clip)CLIP(coveritsuccess),
	[INPUT_TOUCH] = &(const struct audio_clip)CLIP(touchitsuccess),
	[INPUT_TWIRL] = &(const struct audio_clip)CLIP(twirlitsuccess),
	[INPUT_TWIST] = &(const struct audio_clip)CLIP(twistitsuccess),
	[INPUT_MOVE] = &(const struct audio_clip)CLIP(moveitsuccess),
	[INPUT_WARM] = &(const struct audio_clip)CLIP(warmitsuccess),
	[INPUT_SAY] = &(const struct audio_clip)CLIP(sayitsuccess),
	[INPUT_CHIP] = &(const struct audio_clip)CLIP(chipitsuccess),
};

enum audio_op {
	AUDIO_OP_START,   /* idle prompt: play start.h once */
	AUDIO_OP_BEGIN,   /* (re)start the game playlist at drums1 */
	AUDIO_OP_SUCCESS, /* play an instruction's success clip, then hold */
	AUDIO_OP_OVER,    /* ending.h + start.h, leave game mode */
};

struct audio_cmd {
	uint8_t op;
	uint8_t arg;   /* enum chipit_input_id for AUDIO_OP_SUCCESS/BEGIN */
	uint32_t gen;  /* round generation assigned by audio_game_begin() */
};

#define AUDIO_CMDQ_LEN 8
K_MSGQ_DEFINE(audio_cmdq, sizeof(struct audio_cmd), AUDIO_CMDQ_LEN, 4);

/* Monotonic preemption counter - bumped, never cleared (see file header). */
static atomic_t preempt_gen;
/* The round generation whose drums1 anchor is published (0 = none yet). */
static atomic_t anchor_gen;

static enum { MODE_IDLE, MODE_GAME } mode;
static bool holding;         /* success jingle done; wait for the next BEGIN */
static bool pending_restart; /* BEGIN received; restart from drums1 */
static uint32_t pending_gen; /* the anchor generation for that restart */
static uint8_t instruction = INPUT_CHIP;
static uint8_t pos;          /* 0 = drums1, 1 = voice, 2+ = drum fills */
static bool fill_is_drums1;  /* next fill slot: drums1 (true) or drums2 */
static atomic_t round_seq;   /* one generation per audio_game_begin() */

/*
 * One-shots play immediately and preempt the playlist. Skippable one-shots
 * (the start prompt, the ending jingle) are dropped when a new round
 * begins; a success jingle is not - it must finish before the next
 * round's drums1 (its payoff, and the next round's timing anchor).
 */
#define ONESHOT_MAX 2
static const struct audio_clip *oneshot[ONESHOT_MAX];
static bool oneshot_skippable[ONESHOT_MAX];
static volatile uint8_t oneshot_n; /* written by the audio thread; read by
				    * audio_game_begin() (benign, see there) */

static volatile int64_t anchor_time;
static bool ready;

#define AUDIO_THREAD_STACK_SIZE 2048
static K_THREAD_STACK_DEFINE(audio_stack, AUDIO_THREAD_STACK_SIZE);
static struct k_thread audio_thread_data;

#if DT_NODE_EXISTS(DT_ALIAS(speaker_dac))
#define HAS_DAC 1
static const struct device *const dac_dev = DEVICE_DT_GET(DT_ALIAS(speaker_dac));
#else
#define HAS_DAC 0
#endif

#if DT_NODE_EXISTS(DT_ALIAS(speaker_enable))
#define HAS_SPK_EN 1
static const struct gpio_dt_spec spk_en =
	GPIO_DT_SPEC_GET(DT_ALIAS(speaker_enable), gpios);
#else
#define HAS_SPK_EN 0
#endif

/* ---- buzzer output --------------------------------------------------- */

static void output_write(uint32_t value12)
{
#if HAS_DAC
	/* Write errors are ignored: the timeline must keep running even if
	 * the DAC flakes, or the game would lose sync with the music. */
	(void)dac_write_value(dac_dev, 0U, value12);
#else
	ARG_UNUSED(value12);
#endif
}

static void output_silence(void)
{
	output_write(AUDIO_SILENCE);
}

/* ---- sample pacing --------------------------------------------------- */

/* How far behind the ideal playhead we may fall before re-anchoring. A lag
 * of a tick or two (sleep-boundary overshoot) is caught up silently; anything
 * beyond ~2 ms is a real stall, and rushing it would be audible. */
#define PACE_MAX_LAG_TICKS (CONFIG_SYS_CLOCK_TICKS_PER_SEC / 500)

static int64_t tick_target;
static uint32_t pace_rem;

static void pace_reset(void)
{
	tick_target = k_uptime_ticks();
	pace_rem = 0U;
}

/*
 * Advance the ideal playhead by (ticks per second / 8000) ticks and sleep
 * the difference to it. The remainder accumulates, so the average rate is
 * exact; being late (a slow decode/SPI write overran) skips the sleep
 * instead of slipping further behind.
 */
static void pace_sample(void)
{
	pace_rem += CONFIG_SYS_CLOCK_TICKS_PER_SEC;

	while (pace_rem >= AUDIO_SAMPLE_RATE) {
		tick_target++;
		pace_rem -= AUDIO_SAMPLE_RATE;
	}

	int64_t delta = tick_target - k_uptime_ticks();

	if (delta > 0) {
		k_sleep(K_TICKS((k_ticks_t)delta));
	} else if (delta < -(int64_t)PACE_MAX_LAG_TICKS) {
		/* We fell hopelessly behind - an interrupt-blocked stretch
		 * such as the WS2812B ring bit-banging or an OLED refresh.
		 * Free-running to catch up would rush the remaining samples
		 * and raise their pitch ("fast forward" / chipmunk mode).
		 * Re-anchor the playhead to the current tick instead: the
		 * stalled stretch just plays late, and every sample after
		 * it goes out at the exact 8 kHz spacing again. play_clip()
		 * re-anchors at every clip start, so the lost time never
		 * accumulates across clips. */
		tick_target = k_uptime_ticks();
		pace_rem = 0U;
	}
}

/* ---- IMA-ADPCM decode ------------------------------------------------ */

/* Standard IMA tables - keep in sync with tools/adpcm_encode.py. */
static const int16_t adpcm_step_table[89] = {
	7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31,
	34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143,
	157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544,
	598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707,
	1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871,
	5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899,
	15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767,
};
static const int8_t adpcm_index_table[8] = { -1, -1, -1, -1, 2, 4, 6, 8 };

struct adpcm_state {
	const uint8_t *data;
	uint32_t len;          /* stream bytes */
	uint32_t samples;      /* exact decoded length */
	uint32_t pos;          /* read position in data[] */
	uint32_t emitted;      /* samples emitted so far */
	int32_t predictor;     /* last decoded sample (signed 16-bit) */
	int32_t step_index;    /* 0..88 */
	uint32_t payload_left; /* payload bytes left in the current block */
	uint32_t nibbles_left; /* valid samples left in the current block */
	uint8_t byte;          /* byte holding the pending nibble */
	bool low_next;         /* the low nibble of `byte` comes first */
};

static void adpcm_start(struct adpcm_state *s, const struct audio_clip *clip)
{
	s->data = clip->data;
	s->len = clip->len;
	s->samples = clip->samples;
	s->pos = 0U;
	s->emitted = 0U;
	s->predictor = 0;
	s->step_index = 0;
	s->payload_left = 0U;
	s->nibbles_left = 0U;
	s->byte = 0U;
	s->low_next = true;
}

/*
 * Decode the next sample of the stream. Returns it in the signed 16-bit
 * domain. Blocks are opened on demand: 4-byte header (int16 LE predictor,
 * uint8 step index, uint8 reserved), then 2 samples per byte, low nibble
 * first; only the final block of a stream is shorter than
 * ADPCM_BLOCK_BYTES, and its pad nibble is never read (the clip stops
 * after exactly `samples` samples - the timing never shifts).
 */
static int32_t adpcm_decode_one(struct adpcm_state *s)
{
	if (s->nibbles_left == 0U) {
		s->predictor =
			(int16_t)(s->data[s->pos] | ((uint16_t)s->data[s->pos + 1] << 8));
		s->step_index = s->data[s->pos + 2];
		s->pos += 4U;

		uint32_t remaining = s->samples - s->emitted;

		s->payload_left = (remaining >= 2U * ADPCM_BLOCK_BYTES)
					 ? ADPCM_BLOCK_BYTES
					 : (remaining + 1U) / 2U;
		s->nibbles_left = remaining;
		s->low_next = true;
	}

	uint8_t nib;

	if (s->low_next) {
		s->byte = s->data[s->pos++];
		s->payload_left--;
		nib = s->byte & 0x0FU;
		s->low_next = false;
	} else {
		nib = s->byte >> 4;
		s->low_next = true;
	}
	s->nibbles_left--;

	/* Standard IMA nibble decode - mirrors tools/adpcm_encode.py. */
	int32_t step = adpcm_step_table[s->step_index];
	int32_t delta = step >> 3;

	if ((nib & 4U) != 0U) {
		delta += step;
	}
	if ((nib & 2U) != 0U) {
		delta += step >> 1;
	}
	if ((nib & 1U) != 0U) {
		delta += step >> 2;
	}
	if ((nib & 8U) != 0U) {
		delta = -delta;
	}

	s->predictor += delta;
	if (s->predictor > 32767) {
		s->predictor = 32767;
	} else if (s->predictor < -32768) {
		s->predictor = -32768;
	}

	int32_t idx = s->step_index + adpcm_index_table[nib & 7U];

	if (idx < 0) {
		idx = 0;
	} else if (idx > 88) {
		idx = 88;
	}
	s->step_index = idx;
	s->emitted++;

	return s->predictor;
}

/* ---- playback -------------------------------------------------------- */

/*
 * Decode-and-stream one clip. Returns false if a preemption request cut it
 * short. The request is checked for EVERY sample, so a success/failure
 * jingle interrupts the drums at sample granularity (about a millisecond),
 * never at a block boundary; the output is parked at silence before
 * returning so nothing gets stuck.
 */
static bool play_clip(const struct audio_clip *clip)
{
	if (clip == NULL || clip->data == NULL) {
		return true;
	}

	uint32_t gen = atomic_get(&preempt_gen);
	struct adpcm_state adpcm;

	adpcm_start(&adpcm, clip);
	pace_reset();

	while (adpcm.emitted < adpcm.samples) {
		if (atomic_get(&preempt_gen) != gen) {
			output_silence();
			return false;
		}

		int32_t s = adpcm_decode_one(&adpcm);
		uint32_t v = (uint32_t)(AUDIO_SILENCE + (s >> (int32_t)AUDIO_VOLUME_SHIFT));

		output_write(MIN(v, AUDIO_FULL_SCALE));
		pace_sample();
	}

	return true;
}

/* ---- sequencer ------------------------------------------------------- */

static void drop_skippable_oneshots(void)
{
	uint8_t keep = 0U;

	for (uint8_t i = 0U; i < oneshot_n; i++) {
		if (!oneshot_skippable[i]) {
			oneshot[keep] = oneshot[i];
			oneshot_skippable[keep] = oneshot_skippable[i];
			keep++;
		}
	}
	oneshot_n = keep;
}

static void handle_cmd(const struct audio_cmd *cmd)
{
	switch (cmd->op) {
	case AUDIO_OP_START:
		mode = MODE_IDLE;
		holding = false;
		pending_restart = false;
		oneshot[0] = &clip_start;
		oneshot_skippable[0] = true;
		oneshot[1] = NULL;
		oneshot_skippable[1] = true;
		oneshot_n = 1U;
		break;

	case AUDIO_OP_BEGIN:
		mode = MODE_GAME;
		holding = false;
		pending_restart = true;
		pending_gen = cmd->gen;
		instruction = cmd->arg;
		/* A success jingle still queued or playing finishes first;
		 * anything skippable (start prompt, ending jingle) is
		 * dropped so the round starts right away. */
		drop_skippable_oneshots();
		break;

	case AUDIO_OP_SUCCESS: {
		const struct audio_clip *clip = success_clips[cmd->arg];

		oneshot[0] = (clip != NULL) ? clip : &clip_drums2;
		oneshot_skippable[0] = false; /* protected from AUDIO_OP_BEGIN */
		oneshot[1] = NULL;
		oneshot_skippable[1] = true;
		oneshot_n = 1U;
		holding = true;
		break;
	}

	case AUDIO_OP_OVER:
		mode = MODE_IDLE;
		holding = false;
		pending_restart = false;
		oneshot[0] = &clip_ending;
		oneshot_skippable[0] = true;
		oneshot[1] = &clip_start;
		oneshot_skippable[1] = true;
		oneshot_n = 2U;
		break;
	}
}

static void run_sequencer(void)
{
	struct audio_cmd cmd;

	for (;;) {
		bool preempted;

		if (oneshot_n > 0U) {
			/* Play the queued one-shots. An aborted clip is
			 * consumed either way - a preempting command has
			 * already decided what happens next. */
			const struct audio_clip *clip = oneshot[0];

			oneshot[0] = oneshot[1];
			oneshot_skippable[0] = oneshot_skippable[1];
			oneshot_n--;
			preempted = !play_clip(clip);
		} else if (mode == MODE_GAME && !holding) {
			const struct audio_clip *step;

			if (pending_restart) {
				pos = 0U;
				fill_is_drums1 = true; /* fills open with drums1 */
				pending_restart = false;
			}

			if (pos == 0U) {
				/* Publish the round anchor the moment drums1
				 * starts (see audio.h): game.c keys every
				 * deadline off this instant, and the
				 * generation is the one audio_game_begin()
				 * handed back to the game. */
				anchor_time = k_uptime_get();
				atomic_set(&anchor_gen, (atomic_val_t)pending_gen);
				step = &clip_drums1;
			} else if (pos == 1U) {
				/* The instruction's voice plays ONCE, right
				 * after drums1; every slot after it is a
				 * drums1/drums2 fill, alternating. */
				step = voice_clips[instruction];
				if (step == NULL) {
					step = &clip_drums2;
				}
			} else {
				/* Alternate the fills like the toy's beat
				 * loop: drums1, drums2, drums1, ... instead
				 * of drums2 forever. */
				step = fill_is_drums1 ? &clip_drums1 : &clip_drums2;
				fill_is_drums1 = !fill_is_drums1;
			}
			if (pos < 2U) {
				pos++; /* saturates: the fills loop forever */
			}
			preempted = !play_clip(step);
		} else {
			break; /* idle (or holding): wait for the next command */
		}

		if (preempted) {
			/*
			 * A preemption request cut the clip. submit() bumps
			 * the counter and enqueues right after, so the
			 * command is in the queue or lands within a few
			 * cycles: wait for it here, at silence, and handle
			 * it BEFORE anything else plays. This is what makes
			 * "abort" and "command" one atomic step.
			 */
			if (k_msgq_get(&audio_cmdq, &cmd, K_FOREVER) == 0) {
				handle_cmd(&cmd);
			}
			while (k_msgq_get(&audio_cmdq, &cmd, K_NO_WAIT) == 0) {
				handle_cmd(&cmd);
			}
		}
	}
}

static void audio_thread_fn(void *p1, void *p2, void *p3)
{
	struct audio_cmd cmd;

	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	for (;;) {
		if (k_msgq_get(&audio_cmdq, &cmd, K_FOREVER) != 0) {
			continue;
		}
		handle_cmd(&cmd);
		run_sequencer();
		if (mode == MODE_IDLE && oneshot_n == 0U) {
			output_silence(); /* park the buzzer while idle */
		}
	}
}

/* ---- API ------------------------------------------------------------- */

static void submit(uint8_t op, uint8_t arg)
{
	struct audio_cmd cmd = { .op = op, .arg = arg, .gen = 0U };

	if (!ready) {
		return;
	}
	/*
	 * Bump BEFORE enqueueing: a playing clip sees the request, aborts
	 * and then blocks until the command shows up (run_sequencer). The
	 * counter is never cleared, so the request cannot be lost.
	 */
	atomic_inc(&preempt_gen);
	(void)k_msgq_put(&audio_cmdq, &cmd, K_FOREVER);
}

int audio_init(void)
{
	int ret = 0;

#if HAS_DAC
	if (!device_is_ready(dac_dev)) {
		LOG_WRN("DAC %s not ready: audio timing only, no sound",
			dac_dev->name);
	} else {
		static const struct dac_channel_cfg ch = {
			.channel_id = 0U,
			.resolution = 12U,
		};
		ret = dac_channel_setup(dac_dev, &ch);
		if (ret < 0) {
			LOG_WRN("dac_channel_setup failed (%d): no sound", ret);
		} else {
			output_silence();
		}
	}
#else
	LOG_WRN("No speaker-dac alias in DT: audio timing only, no sound");
#endif

#if HAS_SPK_EN
	if (gpio_is_ready_dt(&spk_en)) {
		ret = gpio_pin_configure_dt(&spk_en, GPIO_OUTPUT_ACTIVE);
		if (ret < 0) {
			LOG_WRN("SPEAKER_ENABLE configure failed (%d)", ret);
		}
	} else {
		LOG_WRN("SPEAKER_ENABLE GPIO not ready");
	}
#endif

	ready = true;

	k_tid_t tid = k_thread_create(&audio_thread_data, audio_stack,
				      K_THREAD_STACK_SIZEOF(audio_stack),
				      audio_thread_fn, NULL, NULL, NULL,
				      K_PRIO_COOP(CONFIG_NUM_COOP_PRIORITIES - 1),
				      0, K_NO_WAIT);
	k_thread_name_set(tid, "chipit_audio");

	return 0;
}

void audio_play_start(void)
{
	submit(AUDIO_OP_START, 0U);
}

uint32_t audio_game_begin(enum chipit_input_id id)
{
	if (!ready || (uint8_t)id >= INPUT_COUNT) {
		return 0U;
	}

	struct audio_cmd cmd = {
		.op = AUDIO_OP_BEGIN,
		.arg = (uint8_t)id,
		/* Assign THIS round's generation now, in submission order.
		 * The sequencer publishes it as the anchor when this
		 * round's drums1 actually starts (after any success
		 * jingle), so the game can wait for exactly this round. */
		.gen = atomic_add(&round_seq, 1) + 1U,
	};

	/*
	 * Cut whatever is playing NOW - except a success jingle: it must
	 * finish before the next drums1. The decision reads audio-thread
	 * state racily, but both stale outcomes are benign: a stale
	 * "jingle playing" only spares a jingle that is about to finish
	 * anyway, and a stale "nothing playing" cuts nothing or cuts a
	 * skippable stage, which is what BEGIN does regardless.
	 */
	if (oneshot_n == 0U || oneshot_skippable[0]) {
		atomic_inc(&preempt_gen);
	}

	(void)k_msgq_put(&audio_cmdq, &cmd, K_FOREVER);

	return cmd.gen;
}

void audio_play_success(enum chipit_input_id id)
{
	if ((uint8_t)id < INPUT_COUNT) {
		submit(AUDIO_OP_SUCCESS, (uint8_t)id);
	}
}

void audio_game_over(void)
{
	submit(AUDIO_OP_OVER, 0U);
}

uint32_t audio_anchor_generation(void)
{
	return (uint32_t)atomic_get(&anchor_gen);
}

int64_t audio_anchor_time(void)
{
	/* anchor_time is written before the generation is published, so a
	 * stable generation means the timestamp is valid. */
	uint32_t g1, g2;
	int64_t t;

	do {
		g1 = (uint32_t)atomic_get(&anchor_gen);
		t = anchor_time;
		g2 = (uint32_t)atomic_get(&anchor_gen);
	} while (g1 != g2);

	return t;
}