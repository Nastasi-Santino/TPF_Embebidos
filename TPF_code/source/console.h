/***************************************************************************//**
  @file     console.h
  @brief    Administration console over UART0 / OpenSDA USB (iteration 6)
  @details  The FRDM-K64F debugger (OpenSDA) also exposes a virtual COM port
            wired to UART0 (PTB16/PTB17): with the same USB cable, any
            terminal at 115200 8N1 talks to the board. Everything the
            administrator needs to know goes through here (nothing new is
            stored in the flash):
              - boot report: reset cause, self-test, black box;
              - live events (accesses, refusals, admin actions);
              - tasks, interrupts, CPU load, sleeping time, flash wear;
              - the execution trace for the Gantt chart;
              - fault injection and the crypto benchmark (admin session).
            Type "ayuda" for the list of commands.

            Its own thread (lowest application priority but the monitor's
            supervision) waits with OSPendMulti on two kernel objects: the
            UART receive semaphore and its event queue. The other threads
            never print: they post an event (non-blocking, by value inside
            the queue pointer) and the console formats it.
 ******************************************************************************/

#ifndef CONSOLE_H_
#define CONSOLE_H_

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include <stdint.h>
#include <stdbool.h>

/*******************************************************************************
 * CONSTANT AND MACRO DEFINITIONS USING #DEFINE
 ******************************************************************************/

#define CONSOLE_QUEUE_SIZE      16U

/*******************************************************************************
 * ENUMERATIONS AND STRUCTURES AND TYPEDEFS
 ******************************************************************************/

/** Events for the live log (a: first argument, b: second) */
typedef enum
{
    CON_EV_NONE = 0,
    CON_EV_ACCESS_IN,       /**< a: user, b: floor << 4 | persons */
    CON_EV_ACCESS_OUT,      /**< a: user, b: floor << 4 | persons */
    CON_EV_ACCESS,          /**< a: user (no floor: not counted) */
    CON_EV_FLOOR_FULL,      /**< a: user, b: floor */
    CON_EV_WRONG_PIN,       /**< a: user, b: consecutive failures */
    CON_EV_BLOCKED,         /**< a: user */
    CON_EV_UNKNOWN_ID,
    CON_EV_CARD_INVALID,
    CON_EV_ADMIN_IN,
    CON_EV_ADMIN_OUT,
    CON_EV_USER_ADDED,      /**< a: user, b: floor */
    CON_EV_USER_DELETED,    /**< a: user */
    CON_EV_PIN_CHANGED,     /**< a: user */
    CON_EV_COUNTERS_RESET,
    CON_EV_SETTING,         /**< a: 0 colors / 1 brightness, b: value */
    CON_EV_STORAGE_ERROR,
    CON_EV_DEMO,            /**< a: 1 start, 0 end */
    CON_EV_REST,            /**< a: 1 rest mode, 0 awake */
    CON_EV_TASK_HUNG,       /**< a: sup_id_t, b: silence in tenths of a second */
    CON_EV_DB_MIGRATED,     /**< a: format found, b: users */
    CON_EV_FAULT_ARMED      /**< a: fault_kind_t */
} con_event_t;

/*******************************************************************************
 * FUNCTION PROTOTYPES WITH GLOBAL SCOPE
 ******************************************************************************/

/**
 * @brief UART0 and the event queue. Call from the start task.
 * @return true on success.
 */
bool Console_Init(void);

/**
 * @brief Console thread body.
 */
void Console_Task(void *p_arg);

/**
 * @brief Posts an event for the live log. Never blocks (dropped if the
 *        queue is full). Any task.
 */
void console_event(con_event_t event, uint8_t a, uint8_t b);

#endif /* CONSOLE_H_ */
