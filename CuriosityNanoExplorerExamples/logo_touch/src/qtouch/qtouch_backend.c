/* SPDX-License-Identifier: Apache-2.0 */

/*
 * Logo touch backend for the SAM E51 Curiosity Nano.
 *
 * Runs the MCC-generated Microchip QTouch configuration in config/touch/
 * under Zephyr. The SAM E51 PTC is part of ADC0, so this file:
 * - enables the ADC0 bus and generic clocks (8 MHz from GCLK3, set in the
 *   board overlay to match the clock MCC generated the touch settings for),
 * - sets up ADC0 as the generated Harmony ADC0_Initialize() does,
 * - routes PA03 (PTC Y0) to the PTC,
 * - connects the ADC0 RESRDY interrupt to the touch.c handler,
 * - implements the Harmony RTC timer API touch.c uses for its measurement
 *   tick with a k_timer,
 * - runs touch_process() in a thread after every tick.
 */

#include <errno.h>
#include <stdbool.h>

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/clock_control.h>
#include <zephyr/drivers/clock_control/mchp_clock_control.h>
#include <zephyr/irq.h>
#include <zephyr/kernel.h>
#include <zephyr/spinlock.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/util.h>

#include <soc.h>

#include "interrupts.h"
#include "peripheral/rtc/plib_rtc.h"
#include "touch/touch.h"
#include "../touch_backend.h"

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

/* Time touch_backend_read() waits for a new measurement. */
#define QTOUCH_READ_TIMEOUT_MS 200

#define QTOUCH_THREAD_STACK_SIZE 1024

static RTC_TIMER32_CALLBACK rtc_callback;
static uintptr_t rtc_context;
static uint32_t rtc_period_ms;

static K_SEM_DEFINE(tick_sem, 0, 1);
static K_SEM_DEFINE(reading_sem, 0, 1);

static struct k_spinlock reading_lock;
static struct touch_reading latest_reading;
static int latest_status;

static K_THREAD_STACK_DEFINE(qtouch_stack, QTOUCH_THREAD_STACK_SIZE);
static struct k_thread qtouch_thread_data;

static void tick_expiry(struct k_timer *timer)
{
	ARG_UNUSED(timer);

	if (rtc_callback != NULL) {
		/* touch.c ignores the interrupt cause. */
		rtc_callback(0U, rtc_context);
	}
	k_sem_give(&tick_sem);
}

static K_TIMER_DEFINE(tick_timer, tick_expiry, NULL);

void RTC_Timer32CallbackRegister(RTC_TIMER32_CALLBACK callback, uintptr_t context)
{
	rtc_callback = callback;
	rtc_context = context;
}

void RTC_Timer32Start(void)
{
	k_timer_start(&tick_timer, K_MSEC(rtc_period_ms), K_MSEC(rtc_period_ms));
}

void RTC_Timer32Stop(void)
{
	k_timer_stop(&tick_timer);
}

void RTC_Timer32CounterSet(uint32_t count)
{
	/* A k_timer restarts its period when started; there is no counter. */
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
 * prescaler, sampling, reference and input settings.
 */
static void qtouch_init_adc(void)
{
	adc_registers_t *adc = ADC0_REGS;
	uint32_t sw0 = *(const volatile uint32_t *)SW0_ADDR;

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

static void qtouch_publish(int status)
{
	k_spinlock_key_t key = k_spin_lock(&reading_lock);

	latest_status = status;
	if (status == 0) {
		latest_reading.signal = get_sensor_node_signal(0U);
		latest_reading.reference = get_sensor_node_reference(0U);
		latest_reading.touched = (get_sensor_state(0U) & KEY_TOUCHED_MASK) != 0U;
	}
	k_spin_unlock(&reading_lock, key);

	k_sem_give(&reading_sem);
}

static void qtouch_thread(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	while (true) {
		uint32_t waited_ms = 0U;

		k_sem_take(&tick_sem, K_FOREVER);

		/*
		 * touch_process() starts a measurement, then runs post-processing
		 * once the PTC interrupt reports it complete. It starts further
		 * measurements (rebursts) itself until the key state is resolved.
		 */
		while (true) {
			touch_process();

			if (measurement_done_touch != 0U) {
				measurement_done_touch = 0U;
				qtouch_publish((module_error_code != 0U) ? -EIO : 0);
				break;
			}

			if (waited_ms >= QTOUCH_MEASURE_TIMEOUT_MS) {
				qtouch_publish(-ETIMEDOUT);
				break;
			}

			k_msleep(1);
			waited_ms++;
		}
	}
}

int touch_backend_init(void)
{
	int ret;

	ret = qtouch_enable_clocks();
	if (ret < 0) {
		return ret;
	}

	qtouch_init_adc();
	qtouch_configure_pin();

	IRQ_CONNECT(DT_IRQ_BY_NAME(ADC0_NODE, resrdy, irq), QTOUCH_IRQ_PRIORITY, qtouch_isr, NULL,
		    0);

	/* Starts the measurement tick and configures the PTC. */
	touch_init();

	irq_enable(DT_IRQ_BY_NAME(ADC0_NODE, resrdy, irq));

	k_thread_create(&qtouch_thread_data, qtouch_stack, K_THREAD_STACK_SIZEOF(qtouch_stack),
			qtouch_thread, NULL, NULL, NULL,
			K_PRIO_COOP(CONFIG_NUM_COOP_PRIORITIES - 1), 0, K_NO_WAIT);
	k_thread_name_set(&qtouch_thread_data, "qtouch");

	return 0;
}

int touch_backend_read(struct touch_reading *reading)
{
	k_spinlock_key_t key;
	int status;

	if (k_sem_take(&reading_sem, K_MSEC(QTOUCH_READ_TIMEOUT_MS)) != 0) {
		return -ETIMEDOUT;
	}

	key = k_spin_lock(&reading_lock);
	status = latest_status;
	*reading = latest_reading;
	k_spin_unlock(&reading_lock, key);

	return status;
}
