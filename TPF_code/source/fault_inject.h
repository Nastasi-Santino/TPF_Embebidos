/***************************************************************************//**
  @file     fault_inject.h
  @brief    Faults on purpose, to show the watchdog and the black box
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
 * @brief Kind from its console name (FAULT_NONE if unknown)
 */
fault_kind_t fault_parse(const char *name);

/**
 * @brief Console name of a kind
 */
const char *fault_name(fault_kind_t kind);

/**
 * @brief Runs one of the CPU faults in the calling task (does not return)
 */
void fault_now(fault_kind_t kind);

/**
 * @brief Infinite loop (called by App for FAULT_HANG)
 */
void fault_spin_forever(void) __attribute__((noreturn));

/**
 * @brief Waits forever on a semaphore nobody posts (called by Vis for FAULT_BLOCK)
 */
void fault_block_forever(void);

#endif /* FAULT_INJECT_H_ */
