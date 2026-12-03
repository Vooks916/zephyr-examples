/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Audio sequencer for the Bop It! game - see audio.h for the API contract.
 *
 * Playback path (Explorer user guide 7.2): the 8 kHz samples are expanded
 * from 8-bit unsigned PCM to the MCP4821's 12-bit range ((sample << shift)
 * centres the waveform at mid-scale) and written at 8000 samples/s through
 * the speaker example's MCP4821 DAC driver (src/dac_mcp4821.c).
 *
 * Pacing: the system tick is used as a fractional accumulator, so the
 * average rate is exactly 8 kHz whatever CONFIG_SYS_CLOCK_TICKS_PER_SEC is
 * (prj.conf sets 32768, whose 30.5 us tick keeps the per-sample jitter to
 * one tick). This replaces the k_busy_wait() pacing of the speaker example,
 * which played slightly flat.
 *
 * Structure: the thread owns a tiny command queue. Commands that arrive
 * while a clip is playing set a preemption flag that the per-sample loop
 * checks, so success/failure clips cut into drums1/drums2 within one
 * sample (125 us). The game playlist (drums1, then alternating voice and
 * drums2 slots) runs until a one-shot preempts it; audio_game_begin()
 * restarts it from drums1. The timeline runs even if the DAC is missing
 * (build for a board without the speaker nodes), so game timing is
 * identical with or without sound.
 */

#include <errno.h>

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/dac.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/util.h>

#include "audio.h"

LOG_MODULE_REGISTER(bopit_audio, CONFIG_LOG_DEFAULT_LEVEL);

/*
 * Clip set. All 16 clips total 108028 samples = 105.5 KiB of rodata, which
 * fits the SAME51 Curiosity Nano but overflows the SAMD21 Curiosity Nano's
 * 128 KiB flash ("region FLASH overflowed by 34704 bytes" with the full
 * set). On boards not known to have flash to spare the slim set is used:
 * ending.h and the Say it!/Warm it! voice+success pairs are compiled out
 * (41.3 KiB freed) and the existing fallbacks kick in - game over goes
 * straight to the start.h prompt, and Say it!/Warm it! announce and
 * celebrate with drums2 fills exactly like Twist it!/Twirl it!, which have
 * no clips at all. Say it! and Warm it! were chosen because their sensors
 * (microphone, temperature) are the slowest to react, which hurts most as
 * the round windows shrink. Override with -DBOPIT_ALL_CLIPS=1 (only on a
 * board with flash to spare).
 */
#if !defined(BOPIT_ALL_CLIPS)
#if defined(CONFIG_BOARD_SAME51_CNANO)
#define BOPIT_ALL_CLIPS 1
#else
#define BOPIT_ALL_CLIPS 0
#endif
#endif

#include "bopitsuccess.h"
#include "bopitvoice.h"
#include "coveritsuccess.h"
#include "coveritvoice.h"
#include "drums1.h"
#include "drums2.h"
#if BOPIT_ALL_CLIPS
#include "ending.h"
#endif
#include "moveitsuccess.h"
#include "moveitvoice.h"
#if BOPIT_ALL_CLIPS
#include "sayitsuccess.h"
#include "sayitvoice.h"
#endif
#include "start.h"
#include "touchitsuccess.h"
#include "touchitvoice.h"
#if BOPIT_ALL_CLIPS
#include "warmitsuccess.h"
#include "warmitvoice.h"
#endif

#define AUDIO_SAMPLE_RATE 8000U

/* 4 = full 12-bit scale (2.048 V p-p with gain-1x). Use 3 (-6 dB) or lower
 * if the little speaker distorts. */
#define AUDIO_VOLUME_SHIFT 4U
#define AUDIO_MIDSCALE (128U << AUDIO_VOLUME_SHIFT)

struct audio_clip {
	const uint8_t *data;
	uint32_t len;
};

#define CLIP(name) { name##_data, (uint32_t)name##_len }

static const struct audio_clip clip_drums1 = CLIP(drums1);
static const struct audio_clip clip_drums2 = CLIP(drums2);
static const struct audio_clip clip_start = CLIP(start);
#if BOPIT_ALL_CLIPS
static const struct audio_clip clip_ending = CLIP(ending);
#define CLIP_ENDING (&clip_ending)
#else
#define CLIP_ENDING NULL /* ending.h compiled out: OVER = prompt only */
#endif

/* TWIST and TWIRL have no voice/success clips in audio/; their voice slot
 * is filled with drums2 and their success is a drums2 fill. On the slim
 * clip set (BOPIT_ALL_CLIPS == 0, see top of file) WARM and SAY join them. */
static const struct audio_clip *const voice_clips[INPUT_COUNT] = {
	[INPUT_COVER] = &(const struct audio_clip)CLIP(coveritvoice),
	[INPUT_TOUCH] = &(const struct audio_clip)CLIP(touchitvoice),
	[INPUT_TWIRL] = NULL,
	[INPUT_TWIST] = NULL,
	[INPUT_MOVE] = &(const struct audio_clip)CLIP(moveitvoice),
#if BOPIT_ALL_CLIPS
	[INPUT_WARM] = &(const struct audio_clip)CLIP(warmitvoice),
	[INPUT_SAY] = &(const struct audio_clip)CLIP(sayitvoice),
#else
	[INPUT_WARM] = NULL, /* warmitvoice.h compiled out: drums2 fill */
	[INPUT_SAY] = NULL,  /* sayitvoice.h compiled out: drums2 fill */
#endif
	[INPUT_BOP] = &(const struct audio_clip)CLIP(bopitvoice),
};

static const struct audio_clip *const success_clips[INPUT_COUNT] = {
	[INPUT_COVER] = &(const struct audio_clip)CLIP(coveritsuccess),
	[INPUT_TOUCH] = &(const struct audio_clip)CLIP(touchitsuccess),
	[INPUT_TWIRL] = NULL,
	[INPUT_TWIST] = NULL,
	[INPUT_MOVE] = &(const struct audio_clip)CLIP(moveitsuccess),
#if BOPIT_ALL_CLIPS
	[INPUT_WARM] = &(const struct audio_clip)CLIP(warmitsuccess),
	[INPUT_SAY] = &(const struct audio_clip)CLIP(sayitsuccess),
#else
	[INPUT_WARM] = NULL, /* warmitsuccess.h compiled out: drums2 fill */
	[INPUT_SAY] = NULL,  /* sayitsuccess.h compiled out: drums2 fill */
#endif
	[INPUT_BOP] = &(const struct audio_clip)CLIP(bopitsuccess),
};

enum audio_op {
	AUDIO_OP_START,   /* idle prompt: play start.h once */
	AUDIO_OP_BEGIN,   /* (re)start the game playlist at drums1 */
	AUDIO_OP_INSTR,   /* voice clip for the next voice slot */
	AUDIO_OP_SUCCESS, /* play an instruction's success clip, then hold */
	AUDIO_OP_OVER,    /* ending.h + start.h, leave game mode */
};

struct audio_cmd {
	uint8_t op;
	uint8_t arg; /* enum bopit_input_id for INSTR/SUCCESS */
};

#define AUDIO_CMDQ_LEN 8
K_MSGQ_DEFINE(audio_cmdq, sizeof(struct audio_cmd), AUDIO_CMDQ_LEN, 4);

static atomic_t preempt_flag; /* checked by the per-sample playback loop */

static enum { MODE_IDLE, MODE_GAME } mode;
static bool holding;         /* success jingle done; wait for BEGIN */
static bool pending_restart; /* BEGIN received; restart from drums1 */
static uint8_t instruction = INPUT_BOP;
static uint8_t pos;          /* playlist position: 0 = drums1 */

/* One-shots play immediately and preempt the playlist. */
#define ONESHOT_MAX 2
static const struct audio_clip *oneshot[ONESHOT_MAX];
static uint8_t oneshot_n;

static atomic_t anchor_gen;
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

/* ---- sample pacing -------------------------------------------------- */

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
 * exact; being late (SPI write overran) skips the sleep instead of
 * slipping further behind.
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
	}
}

/* ---- playback ------------------------------------------------------- */

/*
 * Stream one clip. Returns false if a preemption request arrived while
 * playing (checked per sample, so the cut happens within 125 us).
 */
static bool play_clip(const struct audio_clip *clip)
{
	if (clip == NULL || clip->data == NULL) {
		return true;
	}

	pace_reset();

	for (uint32_t i = 0U; i < clip->len; i++) {
		if (atomic_get(&preempt_flag) != 0) {
			return false;
		}
#if HAS_DAC
		/* Write errors are ignored: the timeline must keep running
		 * even if the DAC flakes, or the game would lose sync. */
		(void)dac_write_value(dac_dev, 0U,
				      (uint32_t)clip->data[i] << AUDIO_VOLUME_SHIFT);
#endif
		pace_sample();
	}

	return true;
}

/* ---- sequencer ------------------------------------------------------ */

static void handle_cmd(const struct audio_cmd *cmd)
{
	switch (cmd->op) {
	case AUDIO_OP_START:
		mode = MODE_IDLE;
		holding = false;
		pending_restart = false;
		oneshot[0] = &clip_start;
		oneshot_n = 1U;
		break;

	case AUDIO_OP_BEGIN:
		mode = MODE_GAME;
		holding = false;
		pending_restart = true;
		break;

	case AUDIO_OP_INSTR:
		instruction = cmd->arg;
		break;

	case AUDIO_OP_SUCCESS: {
		const struct audio_clip *clip =
			success_clips[cmd->arg];

		oneshot[0] = (clip != NULL) ? clip : &clip_drums2;
		oneshot_n = 1U;
		holding = true;
		break;
	}

	case AUDIO_OP_OVER:
		mode = MODE_IDLE;
		holding = false;
		pending_restart = false;
		/* Slim clip set: CLIP_ENDING is NULL, so play_clip() skips
		 * straight to the start.h prompt. */
		oneshot[0] = CLIP_ENDING;
		oneshot[1] = &clip_start;
		oneshot_n = 2U;
		break;
	}
}

static void run_sequencer(void)
{
	struct audio_cmd cmd;

	for (;;) {
		/*
		 * Command arrival is the preemption point: drain everything
		 * queued, then clear the flag the per-sample loop saw.
		 */
		while (k_msgq_get(&audio_cmdq, &cmd, K_NO_WAIT) == 0) {
			handle_cmd(&cmd);
		}
		atomic_clear(&preempt_flag);

		if (oneshot_n > 0U) {
			const struct audio_clip *clip = oneshot[0];

			oneshot[0] = oneshot[1];
			oneshot_n--;
			play_clip(clip); /* cuts short on a new preemption */
			continue;
		}

		if (mode != MODE_GAME || holding) {
			break; /* idle: wait for the next command */
		}

		const struct audio_clip *step;

		if (pending_restart) {
			pos = 0U;
			pending_restart = false;
		}

		if (pos == 0U) {
			/* Publish the round anchor the moment drums1 starts. */
			anchor_time = k_uptime_get();
			atomic_inc(&anchor_gen);
			step = &clip_drums1;
		} else if ((pos & 1U) != 0U) {
			/* Odd positions are voice slots. */
			step = voice_clips[instruction];
			if (step == NULL) {
				step = &clip_drums2; /* TWIST/TWIRL: drums only */
			}
		} else {
			step = &clip_drums2;
		}
		pos++;

		play_clip(step); /* cuts short on a new preemption */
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

#if HAS_DAC
		/* Park the DAC at mid-scale while idle. */
		if (mode == MODE_IDLE && oneshot_n == 0U) {
			(void)dac_write_value(dac_dev, 0U, AUDIO_MIDSCALE);
		}
#endif
	}
}

/* ---- API ------------------------------------------------------------ */

static void submit(uint8_t op, uint8_t arg, bool preempt)
{
	struct audio_cmd cmd = { .op = op, .arg = arg };

	if (!ready) {
		return;
	}
	if (preempt) {
		/* Set before enqueueing so a playing clip aborts into a
		 * queue that surely holds the request. */
		atomic_set(&preempt_flag, 1);
	}
	(void)k_msgq_put(&audio_cmdq, &cmd, K_NO_WAIT);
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
			.buffered = true,
		};

		ret = dac_channel_setup(dac_dev, &ch);
		if (ret < 0) {
			LOG_WRN("dac_channel_setup failed (%d): no sound", ret);
		} else {
			(void)dac_write_value(dac_dev, 0U, AUDIO_MIDSCALE);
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

	k_thread_name_set(tid, "bopit_audio");

	return 0;
}

void audio_play_start(void)
{
	submit(AUDIO_OP_START, 0U, true);
}

void audio_set_instruction(enum bopit_input_id id)
{
	if ((uint8_t)id < INPUT_COUNT) {
		submit(AUDIO_OP_INSTR, (uint8_t)id, false);
	}
}

void audio_game_begin(void)
{
	submit(AUDIO_OP_BEGIN, 0U, false);
}

void audio_play_success(enum bopit_input_id id)
{
	if ((uint8_t)id < INPUT_COUNT) {
		submit(AUDIO_OP_SUCCESS, (uint8_t)id, true);
	}
}

void audio_game_over(void)
{
	submit(AUDIO_OP_OVER, 0U, true);
}

uint32_t audio_anchor_generation(void)
{
	return atomic_get(&anchor_gen);
}

int64_t audio_anchor_time(void)
{
	/* anchor_time is written before the generation is bumped, so a
	 * stable generation means the timestamp is valid. */
	uint32_t g1, g2;
	int64_t t;

	do {
		g1 = atomic_get(&anchor_gen);
		t = anchor_time;
		g2 = atomic_get(&anchor_gen);
	} while (g1 != g2);

	return t;
}
