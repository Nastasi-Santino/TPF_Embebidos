/***************************************************************************//**
  @file     power.h
  @brief    Low power: the idle task sleeps (WFI) and CPU load measurement
  @details  Iteration 6 (TPF "bajo consumo").

            1. SLEEP IN THE IDLE TASK. uC/OS-III runs its idle task whenever
               no other task is ready; its hook (OSIdleTaskHook ->
               OS_AppIdleTaskHookPtr) executes WFI. The Cortex-M4 stops its
               clock until the next interrupt (K64 WAIT mode: core clock off,
               bus clock, PIT, DMA, FTM and UART keep running, so the display
               multiplexing, the matrix DMA and the console never notice).
               The sequence is
                   PRIMASK = 1;  t0 = now;  WFI;  t1 = now;  PRIMASK = 0;
               With PRIMASK set, a pending interrupt still wakes the core but
               its ISR runs only after PRIMASK = 0, so [t0, t1] is exactly the
               time the core slept (the classic race "an interrupt between
               the check and the WFI" cannot happen either).

            2. CPU LOAD. The uC/OS-III statistic task estimates the load by
               counting idle loop iterations; with WFI the idle task loops
               once per interrupt, so that number becomes meaningless. The
               load is measured instead from the time stamps of trace.c:
                 load  = 1 - (time of the idle task) / (total time)
                 awake = 1 - (time sleeping in WFI)  / (total time)
               updated every second by the monitor (power_update()).

            The "rest" mode (display off, matrix dimmed after a minute
            without users) is driven by the application (App.c): it is about
            the LEDs, which draw far more than the microcontroller.
 ******************************************************************************/

#ifndef POWER_H_
#define POWER_H_

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include <stdint.h>
#include <stdbool.h>
#include "trace.h"

/*******************************************************************************
 * ENUMERATIONS AND STRUCTURES AND TYPEDEFS
 ******************************************************************************/

/** Measurements of the last window (about one second) */
typedef struct
{
    uint32_t window_ms;                     /**< Length of the window */
    uint16_t load;                          /**< CPU load, hundredths of % (0..10000) */
    uint16_t awake;                         /**< Core awake (not in WFI), hundredths of % */
    uint16_t isr;                           /**< Instrumented ISRs, hundredths of % */
    uint16_t task[TRACE_MAX_TASKS];         /**< Each task (ISRs excluded), hundredths of % */
    uint32_t wakeups_per_s;                 /**< WFI exits per second */
    uint32_t switches_per_s;                /**< Context switches per second */
} power_window_t;

/*******************************************************************************
 * FUNCTION PROTOTYPES WITH GLOBAL SCOPE
 ******************************************************************************/

/**
 * @brief Installs the idle hook. WFI stays off until power_wfi(true), so the
 *        statistic task can calibrate first.
 */
void power_init(void);

/**
 * @brief Enables or disables WFI in the idle task (console "energia wfi").
 */
void power_wfi(bool on);
bool power_wfi_enabled(void);

/**
 * @brief Closes the current window and starts a new one (monitor, every second).
 */
void power_update(void);

/**
 * @brief Copy of the last window.
 */
void power_window(power_window_t *out);

/**
 * @brief CPU load of the last window and its maximum (hundredths of %).
 */
uint16_t power_cpu_load(void);
uint16_t power_cpu_load_max(void);

#endif /* POWER_H_ */
