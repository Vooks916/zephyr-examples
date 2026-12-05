/* SPDX-License-Identifier: Apache-2.0 */
/*
 * "Chip It!" - press the standalone capacitive touch button under the
 * Microchip logo on the Curiosity Nano Explorer (the logo_touch example's
 * sensor, TS4 at J404).
 *
 * Detection is deliberately forgiving: any touch measured while this input
 * is polled completes the round, including one already held when the round
 * was armed - a press is a moment, and the 20 ms poll could otherwise miss
 * a quick tap between arm() and the first poll(). The logo also doubles as
 * a "touch to start" button on the start screen, and touching it while
 * another instruction is the target is a wrong action (can_fail = true).
 *
 * SAM D21: FreeTouch backend (src/touch/freetouch_backend.c).
 * SAM E51: QTouch backend (src/touch/qtouch/qtouch_backend.c), which runs
 * its ADC0 measurement on demand from the calling (game) thread.
 */
#include "input.h"
#include "touch_backend.h"

static int init(void)
{
	return touch_backend_init();
}

static void arm(void)
{
	struct touch_reading reading;

	/* Fresh measurement so the sensor reference is up to date for this
	 * round; poll() completes on any touch (see the comment above). */
	(void)touch_backend_read(&reading);
}

static enum input_state poll(void)
{
	struct touch_reading reading;

	if (touch_backend_read(&reading) != 0) {
		return INPUT_IDLE;
	}
	return reading.touched ? INPUT_COMPLETE : INPUT_IDLE;
}

const struct chipit_input input_chip = {
	.verb = "CHIP",
	.can_fail = true,
	.init = init, .arm = arm, .poll = poll,
};
