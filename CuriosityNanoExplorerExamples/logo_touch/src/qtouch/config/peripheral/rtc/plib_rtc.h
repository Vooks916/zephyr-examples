/* SPDX-License-Identifier: Apache-2.0 */

/*
 * Stand-in for the Harmony RTC peripheral library that the MCC-generated
 * touch.c uses for its measurement tick. qtouch_backend.c implements these
 * functions with a k_timer; the compare value is the period in
 * milliseconds, as touch.c passes DEF_TOUCH_MEASUREMENT_PERIOD_MS.
 */

#ifndef LOGO_TOUCH_QTOUCH_PLIB_RTC_H
#define LOGO_TOUCH_QTOUCH_PLIB_RTC_H

#include <stdint.h>

typedef uint32_t RTC_TIMER32_INT_MASK;

typedef void (*RTC_TIMER32_CALLBACK)(RTC_TIMER32_INT_MASK intCause, uintptr_t context);

void RTC_Timer32CallbackRegister(RTC_TIMER32_CALLBACK callback, uintptr_t context);
void RTC_Timer32Start(void);
void RTC_Timer32Stop(void);
void RTC_Timer32CounterSet(uint32_t count);
void RTC_Timer32Compare0Set(uint32_t compareValue);

#endif /* LOGO_TOUCH_QTOUCH_PLIB_RTC_H */
