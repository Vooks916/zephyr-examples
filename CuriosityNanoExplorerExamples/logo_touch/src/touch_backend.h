/* SPDX-License-Identifier: Apache-2.0 */

/*
 * Board-independent interface to the logo touch button.
 *
 * SAM D21: freetouch_backend.c, using the Adafruit FreeTouch PTC driver.
 * SAM E51: qtouch/qtouch_backend.c, using the Microchip QTouch library.
 */

#ifndef LOGO_TOUCH_TOUCH_BACKEND_H
#define LOGO_TOUCH_TOUCH_BACKEND_H

#include <stdbool.h>
#include <stdint.h>

struct touch_reading {
	/* Latest sensor measurement. */
	uint16_t signal;
	/* Untouched reference the measurement is compared against. */
	uint16_t reference;
	bool touched;
};

/**
 * @brief Configure the touch hardware and start measuring.
 *
 * May block while the sensor reference is calibrated.
 *
 * @retval 0 Success
 * @retval -ETIMEDOUT A measurement did not complete
 * @retval -ENODEV A required device is not ready
 * @retval -EINVAL The touch controller clock has an unexpected rate
 */
int touch_backend_init(void);

/**
 * @brief Get the next touch measurement.
 *
 * @param reading Filled in with the measurement.
 *
 * @retval 0 Success
 * @retval -ETIMEDOUT No measurement completed in time
 * @retval -EIO The touch library reported an error
 */
int touch_backend_read(struct touch_reading *reading);

#endif /* LOGO_TOUCH_TOUCH_BACKEND_H */
