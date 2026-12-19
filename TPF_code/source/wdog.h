/***************************************************************************//**
  @file     wdog.h
  @brief    K64 watchdog (WDOG) driver
 ******************************************************************************/

#ifndef WDOG_H_
#define WDOG_H_

#include <stdint.h>
#include <stdbool.h>

/**
 * @brief Enables the watchdog
 * @param timeout_ms Time-out in LPO periods (~1 ms each)
 * @param breadcrumb true: interrupt first, reset ~5 us later
 * @param lock true: no more changes until the next reset
 */
void wdog_enable(uint32_t timeout_ms, bool breadcrumb, bool lock);

/**
 * @brief Disables it (only possible if it was not locked)
 */
void wdog_disable(void);

/**
 * @brief Restarts the time-out
 */
void wdog_refresh(void);

/**
 * @brief True if the watchdog is enabled
 */
bool wdog_enabled(void);

/**
 * @brief Watchdog resets since power-on (hardware counter WDOG_RSTCNT)
 */
uint16_t wdog_reset_count(void);

/**
 * @brief Clears WDOG_RSTCNT (after the start-up test, so it counts only real time-outs)
 */
void wdog_clear_reset_count(void);

#endif /* WDOG_H_ */
