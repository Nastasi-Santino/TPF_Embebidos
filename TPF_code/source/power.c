/***************************************************************************//**
  @file     power.c
  @brief    Low power: the idle task sleeps (WFI) and CPU load measurement
 ******************************************************************************/

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include "power.h"
#include "hardware.h"
#include <os.h>

/*******************************************************************************
 * FUNCTION PROTOTYPES FOR PRIVATE FUNCTIONS WITH FILE LEVEL SCOPE
 ******************************************************************************/

static void idle_hook(void);
static uint16_t percent(uint64_t part, uint64_t whole);

/*******************************************************************************
 * STATIC VARIABLES AND CONST VARIABLES WITH FILE LEVEL SCOPE
 ******************************************************************************/

static volatile bool wfi_on;

/* Window bookkeeping: only the monitor calls power_update(); the readers copy
 * `last` inside a critical section */
static trace_totals_t prev;
static bool           prev_valid;
static power_window_t last;
static uint16_t       load_max;

/*******************************************************************************
 * GLOBAL FUNCTION DEFINITIONS
 ******************************************************************************/

void power_init(void)
{
    CPU_SR_ALLOC();

    /* SLEEPDEEP = 0: WFI enters Sleep = K64 WAIT mode (peripherals keep running) */
    SCB->SCR &= ~SCB_SCR_SLEEPDEEP_Msk;

    CPU_CRITICAL_ENTER();
    OS_AppIdleTaskHookPtr = idle_hook;
    CPU_CRITICAL_EXIT();
}

void power_wfi(bool on)
{
    wfi_on = on;
}

bool power_wfi_enabled(void)
{
    return wfi_on;
}

void power_update(void)
{
    trace_totals_t now;
    power_window_t w;
    CPU_SR_ALLOC();

    trace_totals(&now);

    if(prev_valid)
    {
        uint64_t dt     = now.time - prev.time;
        uint64_t dsleep = now.sleep - prev.sleep;
        uint64_t didle  = now.task[1] - prev.task[1];       /* id 1 = OS idle task (trace_init) */
        uint32_t ms     = (uint32_t)((dt * 1000U) / ts_hz());

        if((dt != 0U) && (ms != 0U))
        {
            w.window_ms = ms;
            w.load  = (uint16_t)(10000U - percent(didle, dt));
            w.awake = (uint16_t)(10000U - percent(dsleep, dt));
            w.isr   = percent(now.isr - prev.isr, dt);
            for(uint8_t i = 0; i < TRACE_MAX_TASKS; i++)
            {
                w.task[i] = percent(now.task[i] - prev.task[i], dt);
            }
            w.wakeups_per_s  = (uint32_t)((((uint64_t)(now.wakeups - prev.wakeups)) * 1000U) / ms);
            w.switches_per_s = (uint32_t)((((uint64_t)(now.switches - prev.switches)) * 1000U) / ms);

            CPU_CRITICAL_ENTER();
            last = w;
            if(w.load > load_max)
            {
                load_max = w.load;
            }
            CPU_CRITICAL_EXIT();
        }
    }

    prev = now;
    prev_valid = true;
}

void power_window(power_window_t *out)
{
    CPU_SR_ALLOC();

    if(out != (power_window_t *)0)
    {
        CPU_CRITICAL_ENTER();
        *out = last;
        CPU_CRITICAL_EXIT();
    }
}

uint16_t power_cpu_load(void)
{
    return last.load;       /* 16-bit read: atomic */
}

uint16_t power_cpu_load_max(void)
{
    return load_max;
}

/*******************************************************************************
 * LOCAL FUNCTION DEFINITIONS
 ******************************************************************************/

/**
 * @brief Hundredths of a percent, rounded.
 */
static uint16_t percent(uint64_t part, uint64_t whole)
{
    uint64_t p;

    if(whole == 0U)
    {
        return 0U;
    }
    p = ((part * 10000U) + (whole / 2U)) / whole;
    return (p > 10000U) ? 10000U : (uint16_t)p;
}

/**
 * @brief uC/OS-III idle task hook: sleep until the next interrupt.
 */
static void idle_hook(void)
{
    uint32_t t0;
    uint32_t t1;

    if(!wfi_on)
    {
        return;
    }

    __disable_irq();
    t0 = ts_now();
    __DSB();
    __WFI();
    t1 = ts_now();
    trace_sleep(t0, t1);
    __enable_irq();
}
