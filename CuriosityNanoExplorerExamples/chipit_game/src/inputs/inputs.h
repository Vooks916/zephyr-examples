/* SPDX-License-Identifier: Apache-2.0 */
#ifndef CHIPIT_INPUTS_H_
#define CHIPIT_INPUTS_H_

#include "input.h"

/* Initialise every input; returns BIT(id) mask of working inputs. */
uint32_t inputs_init(void);
uint32_t inputs_available(void);
const struct chipit_input *inputs_get(enum chipit_input_id id);
/* Capture a fresh baseline for every available input. */
void inputs_arm_all(void);
/* Capture a fresh baseline for one available input (late arming). */
void inputs_arm_one(enum chipit_input_id id);
void inputs_poll_all(enum input_state states[INPUT_COUNT]);

#endif
