/***************************************************************************//**
  @file     timestamp.h
  @brief    Free-running time stamps (iteration 6)
  @details  PIT channel PIT_CH_TIMESTAMP runs as a 32-bit counter clocked by
            the bus clock (50 MHz: 20 ns per tick, wraps every 85.9 s).
            Used by the trace, by the CPU/sleep accounting and to measure
            code (the self-test, the crypto benchmark).

            Why not the DWT cycle counter (what uC/CPU uses)? In WAIT mode
            (WFI, iteration 6) the core clock stops and so does CYCCNT, but
            the bus clock keeps running: the PIT measures sleeping time
            correctly. Differences of two time stamps are valid across one
            wrap: (uint32_t)(t1 - t0).
 ******************************************************************************/

#ifndef TIMESTAMP_H_
#define TIMESTAMP_H_

/*******************************************************************************
 * INCLUDE HEADER FILES
 ******************************************************************************/

#include <stdint.h>
#include "pit.h"
#include "board.h"

/*******************************************************************************
 * FUNCTION PROTOTYPES WITH GLOBAL SCOPE
 ******************************************************************************/

/**
 * @brief Starts the counter. Call once, before anything takes time stamps.
 */
void ts_init(void);

/**
 * @brief Counter frequency in Hz (the bus clock, 50 MHz).
 */
uint32_t ts_hz(void);

/**
 * @brief Ticks to microseconds (up to 2^32 ticks).
 */
uint32_t ts_to_us(uint32_t ticks);

/**
 * @brief Current time stamp (one 32-bit read of the PIT: atomic, ISR safe).
 */
static inline uint32_t ts_now(void)
{
    return pitFreeRunCount(PIT_CH_TIMESTAMP);
}

#endif /* TIMESTAMP_H_ */
