/* SPDX-License-Identifier: Apache-2.0 */

/*
 * Logo touch backend for the SAM E51 Curiosity Nano.
 *
 * Runs the MCC-generated Microchip QTouch configuration in config/touch/
 * under Zephyr. The SAM E51 PTC is part of ADC0, and in this application the
 * Zephyr ADC driver also uses ADC0 (potentiometer + microphone), so unlike
 * the logo_touch example the QTouch library must NOT own ADC0:
 *
 * - the ADC0 generic clock is shared with the touch library: the board
 *   overlay maps it to an 8 MHz GCLK3 (120 MHz FDPLL0 / 15), the clock the
 *   MCC touch configuration was generated for (PRSC_DIV_SEL_4 -> 2 MHz PTC);
 * - measurements run on demand from this file instead of from a periodic
 *   tick: touch_backend_read() calls touch_timer_handler() to arm the
 *   library's measure flag, then pumps touch_process() until the key state
 *   is resolved. Every consumer of ADC0 runs on the game thread, so the
 *   potentiometer/microphone reads and the touch measurements are
 *   serialized by construction;
 * - the ADC0 RESRDY interrupt is shared by re-pointing its handler with
 *   irq_connect_dynamic(): outside a measurement window it belongs to the
 *   Zephyr ADC driver (whose synchronous adc_read() completes through it),
 *   inside a window it belongs to the touch library's handler (touch.c's
 *   ADC0_1_Handler). A second static IRQ_CONNECT() on the same line is
 *   rejected at build time by gen_isr_tables, which is why the handler is
 *   installed dynamically instead (CONFIG_DYNAMIC_INTERRUPTS=y in
 *   boards/same51_cnano.conf);
 * - ADC0 is put into the state the generated Harmony ADC0_Initialize()
 *   leaves it in before every touch measurement and left ENABLED and idle
 *   afterwards, since the Zephyr ADC driver reprograms the same registers
 *   for its own reads - and it only sets CTRLA.ENABLE once at init, so it
 *   must never be handed a disabled ADC.
 */

#include <errno.h>
#include <stdbool.h>

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/clock_control.h>
#include <zephyr/drivers/clock_control/mchp_clock_control.h>
#include <zephyr/irq.h>
#include <zephyr/kernel.h>
#include <zephyr/sw_isr_table.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/util.h>

#include <soc.h>

#include "interrupts.h"
#include "peripheral/rtc/plib_rtc.h"
#include "touch/touch.h"
#include "../touch_backend.h"
#include "../../hw/hw.h"

#define ADC0_NODE DT_NODELABEL(adc0)

/* ADC0 generic clock rate the MCC touch configuration was generated for. */
#define QTOUCH_GCLK_HZ 8000000U

/*
 * Accepted deviation from QTOUCH_GCLK_HZ. FDPLL0 runs at 120.0005 MHz on
 * this board, so GCLK3 is 8000034 Hz rather than exactly 8 MHz.
 */
#define QTOUCH_GCLK_TOLERANCE_HZ (QTOUCH_GCLK_HZ / 100U)

/*
 * PA03 is PTC Y0, peripheral function B. Unlike the SAM D21, PA02 has no
 * PTC line on the SAM E51.
 */
#define TOUCH_PIN 3U

/*
 * touch.c sets the NVIC priority of the PTC interrupt from
 * DEF_PTC_INTERRUPT_PRIORITY (hardware priority 7). Zephyr priority 6 maps
 * to the same hardware priority on this 3-bit priority SoC.
 */
#define QTOUCH_IRQ_PRIORITY 6

/* Longest time one measurement cycle, including rebursts, may take. */
#define QTOUCH_MEASURE_TIMEOUT_MS 50U

/* Cycles run at init so the first acquisition completes node calibration. */
#define QTOUCH_INIT_CYCLES 6U

/* touch.c arms the library's measure flag through this non-static
 * Harmony-generated entry point; declared here because touch.h does not. */
extern void touch_timer_handler(void);

static K_MUTEX_DEFINE(touch_lock);

static RTC_TIMER32_CALLBACK rtc_callback;
static uintptr_t rtc_context;
static uint32_t rtc_period_ms;

static uint32_t irq_num;

/* The Zephyr ADC driver's RESRDY handler, saved at init so that
 * qtouch_measure_cycle() can hand the line back to it after every touch
 * measurement window (see touch_backend_init()). */
static struct _isr_table_entry adc_resrdy_isr_entry;
static unsigned int adc_resrdy_priority;

static bool initialized;

/*
 * touch.c arms its measure flag through the Harmony RTC timer shim. In the
 * on-demand backend nothing is periodic: the shims keep the API the library
 * expects, and touch_backend_read() calls touch_timer_handler() directly.
 */
void RTC_Timer32CallbackRegister(RTC_TIMER32_CALLBACK callback, uintptr_t context)
{
	rtc_callback = callback;
	rtc_context = context;
}

void RTC_Timer32Start(void)
{
	/* Not periodic: measurements are driven by touch_backend_read(). */
}

void RTC_Timer32Stop(void)
{
}

void RTC_Timer32CounterSet(uint32_t count)
{
	ARG_UNUSED(count);
}

void RTC_Timer32Compare0Set(uint32_t compareValue)
{
	rtc_period_ms = compareValue;
}

static void qtouch_isr(const void *arg)
{
	ARG_UNUSED(arg);

	ADC0_1_Handler();
}

static int qtouch_clock_on(const struct device *clock_dev, clock_control_subsys_t subsys)
{
	int ret;

	ret = clock_control_on(clock_dev, subsys);
	if ((ret < 0) && (ret != -EALREADY)) {
		return ret;
	}

	return 0;
}

static int qtouch_enable_clocks(void)
{
	const struct device *clock_dev = DEVICE_DT_GET(DT_NODELABEL(clock));
	clock_control_subsys_t gclk =
		(clock_control_subsys_t)DT_CLOCKS_CELL_BY_NAME(ADC0_NODE, gclk, subsystem);
	clock_control_subsys_t mclk =
		(clock_control_subsys_t)DT_CLOCKS_CELL_BY_NAME(ADC0_NODE, mclk, subsystem);
	uint32_t rate;
	int ret;

	if (!device_is_ready(clock_dev)) {
		return -ENODEV;
	}

	ret = qtouch_clock_on(clock_dev, gclk);
	if (ret < 0) {
		return ret;
	}

	ret = qtouch_clock_on(clock_dev, mclk);
	if (ret < 0) {
		return ret;
	}

	ret = clock_control_get_rate(clock_dev, gclk, &rate);
	if (ret < 0) {
		return ret;
	}

	if ((rate < (QTOUCH_GCLK_HZ - QTOUCH_GCLK_TOLERANCE_HZ)) ||
	    (rate > (QTOUCH_GCLK_HZ + QTOUCH_GCLK_TOLERANCE_HZ))) {
		printk("ADC0 clock is %u Hz, QTouch settings expect %u Hz\n", rate,
		       QTOUCH_GCLK_HZ);
		return -EINVAL;
	}

	return 0;
}

/*
 * Put ADC0 in the state the Harmony ADC0_Initialize() generated alongside
 * the touch configuration leaves it in before touch_init(): reset, factory
 * bias calibration from the NVM software calibration area, and the same
 * prescaler, sampling, reference and input settings. The Zephyr ADC driver
 * reprograms ADC0 for its own reads, so this runs before every touch
 * measurement, not just at init.
 */
static void qtouch_init_adc(void)
{
	adc_registers_t *adc = ADC0_REGS;
	uint32_t sw0 = *(const volatile uint32_t *)SW0_ADDR;

	/* ENABLE must be cleared first: SWRST and the other enable-protected
	 * writes below are discarded while the core (possibly still running
	 * as the PTC from the previous window) is enabled. */
	adc->ADC_CTRLA &= ~ADC_CTRLA_ENABLE_Msk;
	while (adc->ADC_SYNCBUSY != 0U) {
	}

	adc->ADC_CTRLA = ADC_CTRLA_SWRST_Msk;
	while ((adc->ADC_SYNCBUSY & ADC_SYNCBUSY_SWRST_Msk) != 0U) {
	}

	adc->ADC_CALIB = ADC_CALIB_BIASCOMP((sw0 & FUSES_SW0_WORD_0_ADC0_BIASCOMP_Msk) >>
					    FUSES_SW0_WORD_0_ADC0_BIASCOMP_Pos) |
			 ADC_CALIB_BIASR2R((sw0 & FUSES_SW0_WORD_0_ADC0_BIASR2R_Msk) >>
					   FUSES_SW0_WORD_0_ADC0_BIASR2R_Pos) |
			 ADC_CALIB_BIASREFBUF((sw0 & FUSES_SW0_WORD_0_ADC0_BIASREFBUF_Msk) >>
					      FUSES_SW0_WORD_0_ADC0_BIASREFBUF_Pos);

	adc->ADC_CTRLA = ADC_CTRLA_PRESCALER_DIV8;
	adc->ADC_SAMPCTRL = ADC_SAMPCTRL_SAMPLEN(3U);
	adc->ADC_REFCTRL = ADC_REFCTRL_REFSEL_INTVCC1 | ADC_REFCTRL_REFCOMP_Msk;
	adc->ADC_INPUTCTRL = ADC_INPUTCTRL_MUXPOS_AIN0 | ADC_INPUTCTRL_MUXNEG_GND;
	adc->ADC_CTRLB = ADC_CTRLB_RESSEL_12BIT | ADC_CTRLB_WINMODE(0U) | ADC_CTRLB_FREERUN_Msk;
	adc->ADC_INTFLAG = ADC_INTFLAG_Msk;

	while (adc->ADC_SYNCBUSY != 0U) {
	}
}

static void qtouch_configure_pin(void)
{
	port_group_registers_t *group = &PORT_REGS->GROUP[0];
	uint8_t pmux;

	group->PORT_DIRCLR = BIT(TOUCH_PIN);

	/* TOUCH_PIN is odd, so its function is in the PMUXO field. */
	pmux = group->PORT_PMUX[TOUCH_PIN / 2U];
	pmux &= (uint8_t)~PORT_PMUX_PMUXO_Msk;
	pmux |= PORT_PMUX_PMUXO(PORT_PMUX_PMUXO_B_Val);
	group->PORT_PMUX[TOUCH_PIN / 2U] = pmux;
	group->PORT_PINCFG[TOUCH_PIN] |= PORT_PINCFG_PMUXEN_Msk;
}

/*
 * Run one full measurement cycle: arm the library's measure flag, pump
 * touch_process() (which starts the acquisition and then post-processes,
 * with the RESRDY interrupt driving the library in between, rebursts
 * included) until the key state is resolved or the cycle times out.
 *
 * Runs with the RESRDY interrupt enabled only for the duration of the
 * cycle, and leaves ADC0 ENABLED and idle (conversions stopped, flags
 * cleared) for the Zephyr ADC driver, which never re-enables it itself.
 *
 * Returns 0 on success, -ETIMEDOUT if the cycle did not resolve in time,
 * or -EIO if the library reported an error.
 */
static int qtouch_measure_cycle(void)
{
	uint32_t waited_ms = 0U;
	int status = 0;

	qtouch_init_adc();

	/* Take the RESRDY line for the touch library for the duration of the
	 * cycle; the Zephyr ADC driver owns it at all other times. */
	irq_connect_dynamic(irq_num, QTOUCH_IRQ_PRIORITY, qtouch_isr, NULL, 0);
	irq_enable(irq_num);

	/* touch_timer_handler() sets the library's measure flag and advances
	 * its internal timing counters (drift / recalibration). */
	touch_timer_handler();

	while (true) {
		touch_process();

		if (measurement_done_touch != 0U) {
			measurement_done_touch = 0U;
			if (module_error_code != 0U) {
				status = -EIO;
			}
			break;
		}

		if (waited_ms >= QTOUCH_MEASURE_TIMEOUT_MS) {
			status = -ETIMEDOUT;
			break;
		}

		k_msleep(1);
		waited_ms++;
	}

	/* Leave ADC0 ENABLED and idle for the Zephyr ADC driver: the driver
	 * only sets CTRLA.ENABLE once at init and never re-enables a disabled
	 * ADC, so leaving it off here would hang the next synchronous
	 * adc_read() forever (the pot read right after the first touch window
	 * froze the game on the start screen). Disable first so the
	 * enable-protected CTRLB write is accepted even if the touch library
	 * left the core running, then re-enable with FREERUN off. */
	ADC0_REGS->ADC_CTRLA &= ~ADC_CTRLA_ENABLE_Msk;
	while (ADC0_REGS->ADC_SYNCBUSY != 0U) {
	}
	ADC0_REGS->ADC_CTRLB &= ~ADC_CTRLB_FREERUN_Msk;
	while (ADC0_REGS->ADC_SYNCBUSY != 0U) {
	}
	ADC0_REGS->ADC_INTFLAG = ADC_INTFLAG_Msk;

	ADC0_REGS->ADC_CTRLA |= ADC_CTRLA_ENABLE_Msk;
	while (ADC0_REGS->ADC_SYNCBUSY != 0U) {
	}

	/* Hand the RESRDY line back to the Zephyr ADC driver and re-arm the
	 * RESRDY interrupt in the peripheral: the driver only enables it once
	 * at init, and qtouch_init_adc()'s software reset cleared it. Its
	 * synchronous adc_read() would block forever otherwise. */
	irq_connect_dynamic(irq_num, adc_resrdy_priority,
			    adc_resrdy_isr_entry.isr, adc_resrdy_isr_entry.arg, 0);
	irq_enable(irq_num);
	ADC0_REGS->ADC_INTENSET = ADC_INTENSET_RESRDY_Msk;

	/* The touch window left its mux/reference/prescaler in ADC0; force
	 * the next pot/mic read to re-run adc_channel_setup_dt() instead of
	 * trusting analog.c's channel cache. */
	analog_force_reconfig();

	return status;
}

int touch_backend_init(void)
{
	int ret;

	if (initialized) {
		return 0;
	}

	ret = qtouch_enable_clocks();
	if (ret < 0) {
		return ret;
	}

	qtouch_configure_pin();

	irq_num = DT_IRQ_BY_NAME(ADC0_NODE, resrdy, irq);
	adc_resrdy_priority = DT_IRQ_BY_NAME(ADC0_NODE, resrdy, priority);

	/*
	 * The Zephyr ADC driver registered its own handler on the ADC0 RESRDY
	 * line when it initialized (POST_KERNEL, before this app-level init);
	 * a second static IRQ_CONNECT() on the same line is rejected at build
	 * time by gen_isr_tables. Save its table entry so that
	 * qtouch_measure_cycle() can install the touch library's handler for
	 * the duration of a measurement window and hand the line back
	 * afterwards (CONFIG_DYNAMIC_INTERRUPTS is enabled in
	 * boards/same51_cnano.conf).
	 */
#if defined(CONFIG_GEN_SW_ISR_TABLE_SWITCH)
	(void)get_isr_entry(irq_num, &adc_resrdy_isr_entry);
#else
	adc_resrdy_isr_entry = _sw_isr_table[irq_num];
#endif
	if (adc_resrdy_isr_entry.isr == NULL) {
		printk("no ADC driver handler on ADC0 RESRDY irq %u\n", irq_num);
		return -ENODEV;
	}

	/* touch_init() configures the PTC via the library and registers the
	 * (no-op) RTC timer shim. */
	touch_init();

	/* The RESRDY line stays enabled and owned by the Zephyr ADC driver
	 * between measurement windows; qtouch_measure_cycle() swaps handlers
	 * for the duration of each window. */

	/* Let the first cycles complete node calibration and fill the
	 * reference. Results are discarded; transient timeouts are fine
	 * here. */
	for (uint8_t i = 0U; i < QTOUCH_INIT_CYCLES; i++) {
		(void)qtouch_measure_cycle();
		k_msleep(20);
	}

	initialized = true;

	return 0;
}

int touch_backend_read(struct touch_reading *reading)
{
	int status;

	if (!initialized) {
		return -ENODEV;
	}

	if (k_mutex_lock(&touch_lock, K_MSEC(QTOUCH_MEASURE_TIMEOUT_MS)) != 0) {
		return -EBUSY;
	}

	status = qtouch_measure_cycle();

	if (status == 0) {
		reading->signal = get_sensor_node_signal(0U);
		reading->reference = get_sensor_node_reference(0U);
		reading->touched = (get_sensor_state(0U) & KEY_TOUCHED_MASK) != 0U;
	} else {
		reading->signal = 0U;
		reading->reference = 0U;
		reading->touched = false;
	}

	k_mutex_unlock(&touch_lock);

	return status;
}
