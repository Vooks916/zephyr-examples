/* SPDX-License-Identifier: Apache-2.0 */

/*
 * Curiosity Nano Explorer logo touch demo.
 *
 * Detects touch on the standalone capacitive touch button underneath the
 * Microchip logo on the Curiosity Nano Explorer and displays the button
 * state, current sensor reading, and reference value on the 128 x 64 OLED
 * display.
 *
 * The touch measurement is board-specific, see touch_backend.h:
 * - SAM D21 Curiosity Nano: Adafruit FreeTouch PTC driver.
 * - SAM E51 Curiosity Nano: Microchip QTouch library.
 */

#include <errno.h>
#include <stdbool.h>

#include <zephyr/device.h>
#include <zephyr/display/cfb.h>
#include <zephyr/drivers/display.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

#include "touch_backend.h"

#define SAMPLE_PERIOD_MS 20U
/* Redraw period while the touch state is unchanged; a full redraw is slow. */
#define DISPLAY_PERIOD_MS 100

static const struct device *const display_dev = DEVICE_DT_GET(DT_CHOSEN(zephyr_display));

static int show_message(const char *message)
{
	int ret;

	ret = cfb_framebuffer_clear(display_dev, false);
	if (ret < 0) {
		return ret;
	}

	ret = cfb_print(display_dev, "LOGO TOUCH", 0, 0);
	if (ret < 0) {
		return ret;
	}

	ret = cfb_print(display_dev, message, 0, 24);
	if (ret < 0) {
		return ret;
	}

	return cfb_framebuffer_finalize(display_dev);
}

static int show_touch(const struct touch_reading *reading)
{
	char raw_line[24];
	char baseline_line[24];
	int ret;

	ret = cfb_framebuffer_clear(display_dev, false);
	if (ret < 0) {
		return ret;
	}

	snprintk(raw_line, sizeof(raw_line), "RAW: %u", reading->signal);
	snprintk(baseline_line, sizeof(baseline_line), "BASE: %u", reading->reference);

	ret = cfb_print(display_dev, "LOGO TOUCH", 0, 0);
	if (ret < 0) {
		return ret;
	}

	ret = cfb_print(display_dev, reading->touched ? "TOUCHED" : "RELEASED", 0, 16);
	if (ret < 0) {
		return ret;
	}

	ret = cfb_print(display_dev, raw_line, 0, 32);
	if (ret < 0) {
		return ret;
	}

	ret = cfb_print(display_dev, baseline_line, 0, 48);
	if (ret < 0) {
		return ret;
	}

	return cfb_framebuffer_finalize(display_dev);
}

static void report_touch_error(int err)
{
	if (err == -ETIMEDOUT) {
		(void)show_message("PTC TIMEOUT");
		printk("Touch measurement timed out\n");
	} else {
		(void)show_message("TOUCH ERROR");
		printk("Touch error %d\n", err);
	}
}

int main(void)
{
	struct touch_reading reading;
	bool shown_touched = false;
	int64_t next_redraw = 0;
	int ret;

	if (!device_is_ready(display_dev)) {
		printk("Display is not ready\n");
		return 0;
	}

	ret = display_set_pixel_format(display_dev, PIXEL_FORMAT_MONO10);
	if (ret != 0) {
		ret = display_set_pixel_format(display_dev, PIXEL_FORMAT_MONO01);
		if (ret != 0) {
			printk("Unsupported display pixel format\n");
			return 0;
		}
	}

	ret = cfb_framebuffer_init(display_dev);
	if (ret != 0) {
		printk("CFB initialization failed\n");
		return 0;
	}

	ret = cfb_framebuffer_set_font(display_dev, 0);
	if (ret != 0) {
		printk("Font selection failed\n");
		return 0;
	}

	ret = display_blanking_off(display_dev);
	if ((ret != 0) && (ret != -ENOSYS)) {
		printk("Failed to turn display on\n");
		return 0;
	}

	ret = show_message("CALIBRATING");
	if (ret < 0) {
		printk("Failed to update display\n");
		return 0;
	}

	ret = touch_backend_init();
	if (ret < 0) {
		report_touch_error(ret);
		return 0;
	}

	while (true) {
		ret = touch_backend_read(&reading);
		if (ret < 0) {
			report_touch_error(ret);
			return 0;
		}

		if ((reading.touched != shown_touched) || (k_uptime_get() >= next_redraw)) {
			ret = show_touch(&reading);
			if (ret < 0) {
				printk("Display update failed\n");
				return 0;
			}
			shown_touched = reading.touched;
			next_redraw = k_uptime_get() + DISPLAY_PERIOD_MS;
		}

		k_msleep(SAMPLE_PERIOD_MS);
	}
}
