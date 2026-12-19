/***************************************************************************//**
  @file     monitor.h
  @brief    Supervisor: per-task watchdog and periodic measurements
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
#define MONITOR_WDOG_MS         1050U   /**< WDOG time-out */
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
 * @brief Adds a task to the supervision (call before it runs)
 * @param trace_id Its trace id (for the black box)
 */
void sup_register(sup_id_t id, OS_TCB *tcb, uint8_t trace_id, uint32_t deadline_ms);

/**
 * @brief "I am alive" (one 32-bit store: any task, any time)
 */
void sup_checkin(sup_id_t id);

/**
 * @brief Enables the watchdog (call once, after the drivers, before the tasks run)
 */
void monitor_start_watchdog(void);

/**
 * @brief Monitor thread body
 */
void Monitor_Task(void *p_arg);

/**
 * @brief Milliseconds since the last check-in of a task (for the console)
 */
uint32_t sup_silence_ms(sup_id_t id);

/**
 * @brief Name of a supervised task
 */
const char *sup_name(sup_id_t id);

#endif /* MONITOR_H_ */
