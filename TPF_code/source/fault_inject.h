/***************************************************************************//**
  @file     fault_inject.h
  @brief    Faults on purpose, to show the watchdog and the black box (iteration 6)
  @details  Console command "falla <tipo>" (administrator session):

              colgar     App enters an infinite loop (never blocks). The
                         supervisor sees that App stopped checking in, saves
                         it and stops refreshing; the watchdog resets the MCU
                         and its breadcrumb saves the PC of the loop.
              bloquear   Vis waits forever on a semaphore nobody posts (a
                         deadlock). The rest works; the supervisor notices
                         and names the object Vis is waiting on.
              isr        An interrupt (SWI) that never returns: no task runs,
                         not even the supervisor. Only the hardware watchdog
                         saves the day; the breadcrumb shows the ISR number.
              bus        Reads a peripheral whose clock is off (ADC1): the
                         classic Kinetis BusFault (BFAR = the address).
              div0       Integer division by zero with DIV_0_TRP enabled:
                         UsageFault.
              nulo       Calls a NULL function pointer: UsageFault INVSTATE
                         (jump to an even address, Thumb bit clear).
              udf        Executes an undefined instruction: UsageFault.
            After the reset the console shows what happened ("arranque",
            "caja") and the system comes back with its occupancy.
 ******************************************************************************/

#ifndef FAULT_INJECT_H_
#define FAULT_INJECT_H_

#include <stdint.h>

typedef enum
{
    FAULT_NONE = 0,
    FAULT_HANG,         /**< App: infinite loop */
    FAULT_BLOCK,        /**< Vis: pend forever */
    FAULT_ISR,          /**< SWI never returns */
    FAULT_BUS,          /**< Peripheral without clock */
    FAULT_DIV0,         /**< Division by zero */
    FAULT_NULL,         /**< NULL function pointer */
    FAULT_UDF,          /**< Undefined instruction */
    FAULT_COUNT
} fault_kind_t;

/**
 * @brief Kind from its console name (FAULT_NONE if unknown).
 */
fault_kind_t fault_parse(const char *name);

/**
 * @brief Console name of a kind.
 */
const char *fault_name(fault_kind_t kind);

/**
 * @brief Executes FAULT_ISR, FAULT_BUS, FAULT_DIV0, FAULT_NULL or FAULT_UDF
 *        in the calling task (it does not return for those).
 */
void fault_now(fault_kind_t kind);

/**
 * @brief Infinite loop (called by App for FAULT_HANG).
 */
void fault_spin_forever(void) __attribute__((noreturn));

/**
 * @brief Waits forever on a semaphore nobody posts (called by Vis for FAULT_BLOCK).
 */
void fault_block_forever(void);

#endif /* FAULT_INJECT_H_ */
