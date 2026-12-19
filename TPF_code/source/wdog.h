/***************************************************************************//**
  @file     wdog.h
  @brief    K64 watchdog (WDOG) driver (iteration 6)
  @details  The WDOG is an independent timer that resets the MCU if software
            does not "refresh" it in time. Here:
              - Clock: the 1 kHz LPO (CLKSRC = 0), not the bus clock. If the
                PLL or the oscillator died, a watchdog clocked by them could
                stop too; the LPO is a separate oscillator in the PMC.
              - Running in WAIT mode (WAITEN = 1): the idle task sleeps with
                WFI and the watchdog must keep counting.
              - Stopped while the debugger halts the core (DBGEN = 0), so a
                breakpoint never resets the board.
              - ALLOWUPDATE = 0 after the final configuration: until the next
                reset nobody (not even a task gone wild) can disable it.
              - "Debug breadcrumbs" (IRQRSTEN = 1): the time-out first raises
                the WDOG interrupt and the reset comes WCT (256 bus clocks,
                ~5 us) later. The ISR (blackbox.c) saves where the CPU was.
            Unlock: 0xC520 then 0xD928 to UNLOCK (within 20 bus clocks), then
            the registers must be written within WCT. Refresh: 0xA602 then
            0xB480 to REFRESH. Both sequences run with interrupts disabled.
 ******************************************************************************/

#ifndef WDOG_H_
#define WDOG_H_

#include <stdint.h>
#include <stdbool.h>

/**
 * @brief Enables the watchdog.
 * @param timeout_ms Time-out in LPO periods (~1 ms each; the LPO is not
 *        trimmed, so the real time may differ by tens of percent).
 * @param breadcrumb true: interrupt first, reset ~5 us later.
 * @param lock true: ALLOWUPDATE = 0, no more changes until the next reset.
 */
void wdog_enable(uint32_t timeout_ms, bool breadcrumb, bool lock);

/**
 * @brief Disables it (only possible if it was not locked).
 */
void wdog_disable(void);

/**
 * @brief Restarts the time-out.
 */
void wdog_refresh(void);

/**
 * @brief true if the watchdog is enabled.
 */
bool wdog_enabled(void);

/**
 * @brief Watchdog resets since power-on (hardware counter WDOG_RSTCNT).
 */
uint16_t wdog_reset_count(void);

/**
 * @brief Clears WDOG_RSTCNT (after the start-up test, so it counts only real time-outs).
 */
void wdog_clear_reset_count(void);

#endif /* WDOG_H_ */
