/* SPDX-License-Identifier: Apache-2.0 */

/*
 * Stand-in for the Harmony interrupts.h that the MCC-generated touch.c
 * includes. ADC0_1_Handler() is defined in touch.c and connected to the
 * ADC0 RESRDY interrupt by qtouch_backend.c.
 */

#ifndef LOGO_TOUCH_QTOUCH_INTERRUPTS_H
#define LOGO_TOUCH_QTOUCH_INTERRUPTS_H

void ADC0_1_Handler(void);

#endif /* LOGO_TOUCH_QTOUCH_INTERRUPTS_H */
