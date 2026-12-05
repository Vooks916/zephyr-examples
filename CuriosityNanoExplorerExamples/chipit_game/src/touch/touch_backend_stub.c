/* SPDX-License-Identifier: Apache-2.0 */

/*
 * Logo touch backend for boards without a logo touch implementation (no
 * FreeTouch/QTouch backend compiled in). Reports the sensor as unavailable
 * so inputs_init() leaves the CHIP IT! (logo) input out of the game instead
 * of failing the build.
 */
#include <errno.h>

#include "touch_backend.h"

int touch_backend_init(void)
{
	return -ENODEV;
}

int touch_backend_read(struct touch_reading *reading)
{
	reading->signal = 0U;
	reading->reference = 0U;
	reading->touched = false;

	return -ENODEV;
}
