/***************************************************************************//**
  @file     power.h
  @brief    Low power: the idle task sleeps (WFI) and CPU load measurement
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

/* Measurements of the last window (about one second) */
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
 * @brief Installs the idle hook
 */
void power_init(void);

/**
 * @brief Enables or disables WFI in the idle task (console "energia wfi")
 */
void power_wfi(bool on);
bool power_wfi_enabled(void);

/**
 * @brief Closes the current window and starts a new one (monitor, every second)
 */
void power_update(void);

/**
 * @brief Copy of the last window
 */
void power_window(power_window_t *out);

/**
 * @brief CPU load of the last window and its maximum (hundredths of %)
 */
uint16_t power_cpu_load(void);
uint16_t power_cpu_load_max(void);

#endif /* POWER_H_ */
