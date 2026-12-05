/* SPDX-License-Identifier: Apache-2.0 */

/*
 * Logo touch backend for the SAM D21 Curiosity Nano.
 *
 * Uses the open-source Adafruit FreeTouch driver to configure the SAM D21
 * Peripheral Touch Controller (PTC) and read capacitive measurements.
 * Touch detection is a baseline comparison with hysteresis.
 * https://github.com/adafruit/Adafruit_FreeTouch
 */

#include <errno.h>
#include <stdbool.h>

#include <zephyr/kernel.h>

#include <soc.h>

#include "freetouch/adafruit_ptc.h"
#include "touch_backend.h"

#define TOUCH_PIN 2U    /* PA02 */
#define TOUCH_Y_LINE 0U /* PTC Y0 */
#define TOUCH_CALIBRATION_SAMPLES 32U
#define TOUCH_CALIBRATION_PERIOD_MS 50U
/*
 * Measured on the Explorer logo pad: idle noise is about 10 counts peak to
 * peak and a finger raises the signal by about 35.
 */
#define TOUCH_PRESS_DELTA 20
#define TOUCH_RELEASE_DELTA (TOUCH_PRESS_DELTA / 2)
#define TOUCH_CONVERSION_TIMEOUT_MS 20U

static struct adafruit_ptc_config touch_config;
static uint16_t baseline;
static bool touched;

static void touch_enable_clock(void)
{
	unsigned int key;
	uint8_t channel = PTC_GCLK_ID;
	uint32_t clock_config;
	uint32_t previous_generator;

	clock_config = ((uint32_t)channel << GCLK_CLKCTRL_ID_Pos) |
		       (3U << GCLK_CLKCTRL_GEN_Pos);

	key = irq_lock();
	*((volatile uint8_t *)&GCLK->CLKCTRL.reg) = channel;
	previous_generator = GCLK->CLKCTRL.bit.GEN;
	GCLK->CLKCTRL.bit.GEN = 0U;
	GCLK->CLKCTRL.reg &= ~GCLK_CLKCTRL_CLKEN;
	while ((GCLK->CLKCTRL.reg & GCLK_CLKCTRL_CLKEN) != 0U) {
	}
	GCLK->CLKCTRL.bit.GEN = previous_generator;
	GCLK->CLKCTRL.reg = clock_config;
	*((volatile uint8_t *)&GCLK->CLKCTRL.reg) = channel;
	GCLK->CLKCTRL.reg |= GCLK_CLKCTRL_CLKEN;
	irq_unlock(key);

	PM->APBCMASK.reg |= PM_APBCMASK_PTC;
}

static int touch_measure(uint16_t *value)
{
	int64_t deadline;

	adafruit_ptc_start_conversion(PTC, &touch_config);
	deadline = k_uptime_get() + TOUCH_CONVERSION_TIMEOUT_MS;
	while (!adafruit_ptc_is_conversion_finished(PTC)) {
		if (k_uptime_get() >= deadline) {
			return -ETIMEDOUT;
		}
	}

	*value = adafruit_ptc_get_conversion_result(PTC) / 4U;
	return 0;
}

int touch_backend_init(void)
{
	uint32_t total = 0U;
	uint16_t raw;
	int ret;

	adafruit_ptc_get_config_default(&touch_config);
	touch_config.pin = TOUCH_PIN;
	touch_config.yline = TOUCH_Y_LINE;
	touch_enable_clock();
	adafruit_ptc_init(PTC, &touch_config);

	for (uint8_t sample = 0U; sample < TOUCH_CALIBRATION_SAMPLES; sample++) {
		ret = touch_measure(&raw);
		if (ret < 0) {
			return ret;
		}
		total += raw;
		k_msleep(TOUCH_CALIBRATION_PERIOD_MS);
	}
	baseline = total / TOUCH_CALIBRATION_SAMPLES;
	touched = false;

	return 0;
}

int touch_backend_read(struct touch_reading *reading)
{
	int32_t delta;
	uint16_t raw;
	int ret;

	ret = touch_measure(&raw);
	if (ret < 0) {
		return ret;
	}

	delta = (int32_t)raw - baseline;
	if (touched) {
		if (delta <= TOUCH_RELEASE_DELTA) {
			touched = false;
		}
	} else if (delta >= TOUCH_PRESS_DELTA) {
		touched = true;
	} else {
		baseline = (uint16_t)(((uint32_t)baseline * 31U + raw) / 32U);
	}

	reading->signal = raw;
	reading->reference = baseline;
	reading->touched = touched;

	return 0;
}
