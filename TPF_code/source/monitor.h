/***************************************************************************//**
  @file     monitor.h
  @brief    Supervisor: per-task watchdog and periodic measurements (iteration 6)
  @details  The hardware watchdog only knows whether somebody refreshes it.
            One refresh from one place proves very little: the task that
            refreshes may be fine while another one is dead. So:

              - Every supervised task calls sup_checkin() each time it goes
                round its loop (they all wake up at least every 250 ms).
              - The monitor task (highest application priority, period
                100 ms) refreshes the WDOG only if EVERY supervised task
                checked in within its deadline.
              - If one did not, the monitor writes the black box record
                (which task, for how long, what it is waiting on), tells the
                console, and stops refreshing: the WDOG resets the MCU about
                one second later (and its breadcrumb interrupt adds where the
                CPU was at that moment).
              - If the monitor itself cannot run (an ISR that never returns,
                interrupts disabled forever, the tick stopped), nobody
                refreshes and the WDOG resets the MCU anyway.

            When a task is late, every task silent for more than
            SUP_SUSPECT_MS is a suspect, and the one with the highest
            priority is blamed: a high priority task that never blocks
            starves every task below it, so the lower ones are only victims
            (and they may cross their deadline first, if their last
            check-in was a little older).

            The monitor also closes the CPU load window every second
            (power_update()).
 ******************************************************************************/

#ifndef MONITOR_H_
#define MONITOR_H_

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include <stdint.h>
#include <stdbool.h>
#include <os.h>

/*******************************************************************************
 * CONSTANT AND MACRO DEFINITIONS USING #DEFINE
 ******************************************************************************/

#define MONITOR_PERIOD_MS       100U    /**< Supervision and WDOG refresh period */
#define MONITOR_WDOG_MS         1050U   /**< WDOG time-out. Not a multiple of the period: the
                                             breadcrumb must not always catch the monitor itself
                                             (it refreshes at a fixed phase of the tick) */
#define SUP_DEADLINE_MS         1500U   /**< Default longest silence of a supervised task */
#define SUP_SUSPECT_MS          500U    /**< Silent this long when another one is late: suspect too */

/*******************************************************************************
 * ENUMERATIONS AND STRUCTURES AND TYPEDEFS
 ******************************************************************************/

typedef enum
{
    SUP_APP = 0,
    SUP_VIS,
    SUP_CONSOLE,
    SUP_COUNT
} sup_id_t;

/*******************************************************************************
 * FUNCTION PROTOTYPES WITH GLOBAL SCOPE
 ******************************************************************************/

/**
 * @brief Adds a task to the supervision (call before it runs).
 * @param trace_id Its trace id (for the black box).
 */
void sup_register(sup_id_t id, OS_TCB *tcb, uint8_t trace_id, uint32_t deadline_ms);

/**
 * @brief "I am alive" (one 32-bit store: any task, any time).
 */
void sup_checkin(sup_id_t id);

/**
 * @brief Enables the watchdog (call once, after the drivers, before the tasks run).
 */
void monitor_start_watchdog(void);

/**
 * @brief Monitor thread body.
 */
void Monitor_Task(void *p_arg);

/**
 * @brief Milliseconds since the last check-in of a task (for the console).
 */
uint32_t sup_silence_ms(sup_id_t id);

/**
 * @brief Name of a supervised task.
 */
const char *sup_name(sup_id_t id);

#endif /* MONITOR_H_ */
